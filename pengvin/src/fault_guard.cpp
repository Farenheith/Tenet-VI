// SPDX-License-Identifier: GPL-3.0-or-later
// The fault guard and the vectored-exception fixups, over Linux signals.
//
// Follows the kerosene PengVIn port's runtime.cpp (GPL-3.0-or-later): a SIGSEGV/SIGBUS router
// installed in front of PengVIn's own takes a fault only when this thread has an armed PvGuard
// (a __try block), the fault comes from the CPU at an instruction in known code (this library,
// libc/libstdc++/libm/libgcc_s, or the title image), and it is not a write fault PengVIn's
// write watch may own. Everything else is chained to the previous handler as if this shim were
// not there. Host calls (natives, Win64 calls) take the guard aside through PvUnguarded:
// PengVIn recovers its own calls.
//
// On top of the same router, AddVectoredExceptionHandler fixups (world.cpp's cloth-in-zone
// fault) get the faulting register frame as EXCEPTION_POINTERS; a fixup that rewrites it and
// answers EXCEPTION_CONTINUE_EXECUTION resumes the title at the new RIP.
#include "pv_shim.h"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <link.h>
#include <sys/ucontext.h>
#include <sys/syscall.h>
#include <asm/prctl.h>
#include <unistd.h>

// ---- PvGuard --------------------------------------------------------------------------------------

thread_local PvGuard* volatile g_pv_scope __attribute__((tls_model("initial-exec"))) = nullptr;

PvGuard::PvGuard() noexcept : previous(g_pv_scope) { g_pv_scope = this; }

PvGuard::~PvGuard() noexcept {
    armed = false;
    g_pv_scope = previous;
}

PvUnguarded::PvUnguarded() {
    PvGuard* s = g_pv_scope;
    g_pv_scope = nullptr;
    m_saved = s;
}

PvUnguarded::~PvUnguarded() { g_pv_scope = m_saved; }

// ---- the router ------------------------------------------------------------------------------------

namespace {

struct Code {
    uintptr_t lo, hi;
};
constexpr int kMaxCode = 32;
Code g_code[kMaxCode];
int g_code_count = 0;
uintptr_t g_title_lo = 0, g_title_hi = 0;
struct sigaction g_previous[2];  // SIGSEGV, SIGBUS
bool g_installed = false;

constexpr int kMaxFixups = 8;
struct Fixup {
    PVECTORED_EXCEPTION_HANDLER fn = nullptr;
    bool used = false;
};
Fixup g_fixups[kMaxFixups];

[[noreturn]] __attribute__((force_align_arg_pointer, noinline)) void resume_guard() {
    siglongjmp(g_pv_scope->state, 1);
}

bool in_code(uintptr_t pc) {
    if (g_title_lo && pc >= g_title_lo && pc < g_title_hi)
        return true;
    for (int i = 0; i < g_code_count; ++i)
        if (pc >= g_code[i].lo && pc < g_code[i].hi)
            return true;
    return false;
}

bool takes(int sig, const siginfo_t* info, const ucontext_t* uc) {
    if (info->si_code <= 0)
        return false;
    const bool write = uc->uc_mcontext.gregs[REG_ERR] & 2;
    if (write && ((sig == SIGSEGV && info->si_code == SEGV_ACCERR) ||
                  (sig == SIGBUS && info->si_code == BUS_ADRERR)))
        return false;
    return in_code(uintptr_t(uc->uc_mcontext.gregs[REG_RIP]));
}

void chain(int sig, siginfo_t* info, void* uc) {
    const struct sigaction& prev = g_previous[sig == SIGBUS];
    if (prev.sa_flags & SA_SIGINFO) {
        if (reinterpret_cast<void*>(prev.sa_sigaction) != reinterpret_cast<void*>(SIG_DFL) &&
            reinterpret_cast<void*>(prev.sa_sigaction) != reinterpret_cast<void*>(SIG_IGN)) {
            prev.sa_sigaction(sig, info, uc);
            return;
        }
    } else if (prev.sa_handler != SIG_DFL && prev.sa_handler != SIG_IGN) {
        prev.sa_handler(sig);
        return;
    }
    struct sigaction dfl {};
    dfl.sa_handler = SIG_DFL;
    sigaction(sig, &dfl, nullptr);
    if (!info || info->si_code <= 0)
        raise(sig);
}

// Runs the registered fixups with the faulting frame; true when one resumed the title.
bool run_fixups(const siginfo_t* info, ucontext_t* uc) {
    if (!info || info->si_code <= 0)
        return false;
    EXCEPTION_RECORD record {};
    CONTEXT ctx {};
    record.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
    record.ExceptionAddress = static_cast<DWORD64>(uc->uc_mcontext.gregs[REG_RIP]);
#define FILL(fld, greg) ctx.fld = static_cast<DWORD64>(uc->uc_mcontext.gregs[greg])
    FILL(Rax, REG_RAX); FILL(Rcx, REG_RCX); FILL(Rdx, REG_RDX); FILL(Rbx, REG_RBX);
    FILL(Rsp, REG_RSP); FILL(Rbp, REG_RBP); FILL(Rsi, REG_RSI); FILL(Rdi, REG_RDI);
    FILL(R8, REG_R8); FILL(R9, REG_R9); FILL(R10, REG_R10); FILL(R11, REG_R11);
    FILL(R12, REG_R12); FILL(R13, REG_R13); FILL(R14, REG_R14); FILL(R15, REG_R15);
    FILL(Rip, REG_RIP);
#undef FILL
    EXCEPTION_POINTERS pointers {&record, &ctx};
    for (Fixup& f : g_fixups) {
        if (!f.used)
            continue;
        const LONG answer = f.fn(&pointers);
        if (answer == EXCEPTION_CONTINUE_EXECUTION) {
#define WRITE_BACK(fld, greg) uc->uc_mcontext.gregs[greg] = static_cast<greg_t>(ctx.fld)
            WRITE_BACK(Rax, REG_RAX); WRITE_BACK(Rcx, REG_RCX); WRITE_BACK(Rdx, REG_RDX);
            WRITE_BACK(Rbx, REG_RBX); WRITE_BACK(Rsp, REG_RSP); WRITE_BACK(Rbp, REG_RBP);
            WRITE_BACK(Rsi, REG_RSI); WRITE_BACK(Rdi, REG_RDI);
            WRITE_BACK(R8, REG_R8); WRITE_BACK(R9, REG_R9); WRITE_BACK(R10, REG_R10);
            WRITE_BACK(R11, REG_R11); WRITE_BACK(R12, REG_R12); WRITE_BACK(R13, REG_R13);
            WRITE_BACK(R14, REG_R14); WRITE_BACK(R15, REG_R15); WRITE_BACK(Rip, REG_RIP);
#undef WRITE_BACK
            return true;
        }
    }
    return false;
}

void on_fault(int sig, siginfo_t* info, void* ucv) {
    const int saved_errno = errno;
    auto* uc = static_cast<ucontext_t*>(ucv);
    PvGuard* g = g_pv_scope;
    if (g && g->armed && info && uc && takes(sig, info, uc)) {
        g->armed = false;
        uc->uc_mcontext.gregs[REG_RIP] =
            greg_t(reinterpret_cast<uintptr_t>(&resume_guard));
        errno = saved_errno;
        return;
    }
    if (uc && run_fixups(info, uc)) {
        errno = saved_errno;
        return;
    }
    chain(sig, info, ucv);
    errno = saved_errno;
}

int collect(struct dl_phdr_info* info, size_t, void* self) {
    const char* name = info->dlpi_name ? info->dlpi_name : "";
    bool mine = false;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const auto& ph = info->dlpi_phdr[i];
        const uintptr_t lo = info->dlpi_addr + ph.p_vaddr;
        if (ph.p_type == PT_LOAD && uintptr_t(self) >= lo &&
            uintptr_t(self) < lo + ph.p_memsz)
            mine = true;
    }
    const bool runtime = strstr(name, "/libc.so") || strstr(name, "/libstdc++.so") ||
                         strstr(name, "/libm.so") || strstr(name, "/libgcc_s.so");
    if (!mine && !runtime)
        return 0;
    for (int i = 0; i < info->dlpi_phnum && g_code_count < kMaxCode; ++i) {
        const auto& ph = info->dlpi_phdr[i];
        if (ph.p_type == PT_LOAD && (ph.p_flags & PF_X)) {
            const uintptr_t lo = info->dlpi_addr + ph.p_vaddr;
            g_code[g_code_count++] = {lo, lo + ph.p_memsz};
        }
    }
    return 0;
}

}  // namespace

// ---- the TEB stack-bounds swap ----------------------------------------------------------------------

PvTebScope::PvTebScope(uintptr_t low, uintptr_t high) {
    if (!low || !high || high <= low)
        return;
    uintptr_t teb = 0;
    // arch_prctl(ARCH_GET_GS) reads the thread's TEB; PengVIn maps one for its threads.
    if (syscall(SYS_arch_prctl, ARCH_GET_GS, &teb) != 0 || teb == 0)
        return;
    auto* tib = reinterpret_cast<uintptr_t*>(teb);
    // The TEB's self pointer at +0x30 tells it from anything else.
    if (tib[6] != teb)
        return;
    m_teb = teb;
    m_prev_low = tib[1];  // NtTib.StackBase (+0x08)
    m_prev_high = tib[2]; // NtTib.StackLimit (+0x10)
    tib[1] = high;
    tib[2] = low;
    m_swapped = true;
}

PvTebScope::~PvTebScope() {
    if (!m_swapped || !m_teb)
        return;
    auto* tib = reinterpret_cast<uintptr_t*>(m_teb);
    if (tib[6] == m_teb) {  // still our TEB
        tib[1] = m_prev_low;
        tib[2] = m_prev_high;
    }
}

// ---- the script thread's home TEB ---------------------------------------------------------------------
//
// The tick callback runs on the title's script thread, but the port's fibers are pumped from that
// same thread, and a fiber that yields (scriptWait) inside its PvTebScope suspends with the thread
// TEB still pointing at the FIBER's stack — the RAII destructor never runs. When the tick then calls
// into the title (the deferred unpin), the title's stack-zeroing walk reads gs:0x10, finds the
// fiber's bounds — a different stack region — and faults on the fiber's guard page at its first
// step. So: capture the script thread's real stack bounds once at tick entry, before any fiber can
// dirty the TEB, and restore them before the tick runs title code.
namespace pv {
namespace {
uintptr_t g_home_teb_base = 0;  // NtTib.StackBase (+0x08) of the script thread
uintptr_t g_home_teb_limit = 0; // NtTib.StackLimit (+0x10)
bool g_home_teb_captured = false;
int g_teb_diag = 0;

uintptr_t live_teb() {
    uintptr_t teb = 0;
    if (syscall(SYS_arch_prctl, ARCH_GET_GS, &teb) != 0 || teb == 0) return 0;
    auto* tib = reinterpret_cast<uintptr_t*>(teb);
    if (tib[6] != teb) return 0;  // the self pointer at +0x30 tells it from anything else
    return teb;
}
}  // namespace

void capture_tick_teb() {
    if (g_home_teb_captured) return;
    uintptr_t teb = live_teb();
    if (!teb) return;
    auto* tib = reinterpret_cast<uintptr_t*>(teb);
    g_home_teb_base = tib[1];
    g_home_teb_limit = tib[2];
    if (g_home_teb_base || g_home_teb_limit) g_home_teb_captured = true;
    pv::logf("teb: script-thread TEB at tick entry — StackBase=%llx StackLimit=%llx%s",
             (unsigned long long)g_home_teb_base, (unsigned long long)g_home_teb_limit,
             g_home_teb_captured ? "" : "   (empty: the host set no bounds — restore will no-op)");
}

void restore_tick_teb() {
    if (!g_home_teb_captured) return;
    uintptr_t teb = live_teb();
    if (!teb) return;
    auto* tib = reinterpret_cast<uintptr_t*>(teb);
    if (tib[1] == g_home_teb_base && tib[2] == g_home_teb_limit) return;  // already home
    if (g_teb_diag < 6) {
        g_teb_diag++;
        pv::logf("teb: a fiber left the TEB on its own stack (StackBase=%llx StackLimit=%llx) — "
                 "restoring the script thread's home (%llx/%llx) before the tick calls the title",
                 (unsigned long long)tib[1], (unsigned long long)tib[2],
                 (unsigned long long)g_home_teb_base, (unsigned long long)g_home_teb_limit);
    }
    tib[1] = g_home_teb_base;
    tib[2] = g_home_teb_limit;
}

// Diagnostic helper: the live TEB's StackLimit (gs:0x10) right now — the exact value a title
// __chkstk probes. 0 when no TEB is reachable. Used to verify a PvTebScope actually published.
uintptr_t teb_stack_limit_now() {
    uintptr_t teb = live_teb();
    if (!teb)
        return 0;
    return reinterpret_cast<uintptr_t*>(teb)[2];
}

HomeTebScope::HomeTebScope() {
    if (!g_home_teb_captured)
        return;
    uintptr_t teb = live_teb();
    if (!teb)
        return;
    auto* tib = reinterpret_cast<uintptr_t*>(teb);
    if (tib[6] != teb)
        return;  // not a TEB we may touch
    m_teb = teb;
    m_prev_base = tib[1];
    m_prev_limit = tib[2];
    if (tib[1] != g_home_teb_base || tib[2] != g_home_teb_limit) {
        // The TEB holds bounds that are not the script thread's home. These are not the port's
        // fiber stacks (published and restored per turn) — the title set them for its own task
        // stack. Note them (capped) so a crash log can confirm it, then scope home for the unpin
        // and put these back on destruction.
        static int s_diag = 0;
        if (s_diag < 6) {
            s_diag++;
            pv::logf("teb: the drain found the TEB on title-set bounds (StackBase=%llx "
                     "StackLimit=%llx; home %llx/%llx) — the unpin runs on home and these go back "
                     "after, so the title's own task walk does not fault",
                     (unsigned long long)tib[1], (unsigned long long)tib[2],
                     (unsigned long long)g_home_teb_base, (unsigned long long)g_home_teb_limit);
        }
    }
    tib[1] = g_home_teb_base;
    tib[2] = g_home_teb_limit;
    m_active = true;
}

HomeTebScope::~HomeTebScope() {
    if (!m_active || !m_teb)
        return;
    auto* tib = reinterpret_cast<uintptr_t*>(m_teb);
    if (tib[6] == m_teb) {  // still our TEB
        tib[1] = m_prev_base;
        tib[2] = m_prev_limit;
    }
}
}  // namespace pv

// ---- the C surface ------------------------------------------------------------------------------------

extern "C" {

void pv_install_fault_guard() {
    if (g_installed)
        return;
    Dl_info self {};
    if (!dladdr(reinterpret_cast<void*>(&pv_install_fault_guard), &self) || !self.dli_fname ||
        !dlopen(self.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE)) {
        pv::log("fault guard: the library could not be pinned; __try faults are fatal");
        return;
    }
    const pengvin_host_api_t* h = pv::host();
    if (h && h->title_base) {
        g_title_lo = h->title_base;
        g_title_hi = h->title_base + h->title_image_size;
    }
    dl_iterate_phdr(collect, reinterpret_cast<void*>(&pv_install_fault_guard));
    const int signals[2] = {SIGSEGV, SIGBUS};
    for (int i = 0; i < 2; ++i) {
        struct sigaction prev {};
        if (sigaction(signals[i], nullptr, &prev))
            continue;
        g_previous[i] = prev;
        struct sigaction act {};
        act.sa_sigaction = on_fault;
        act.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER | (prev.sa_flags & SA_RESTART);
        act.sa_mask = prev.sa_mask;
        if (sigaction(signals[i], &act, nullptr))
            pv::log("fault guard: the signal handler could not be installed; __try faults are fatal");
    }
    g_installed = true;
}

HANDLE AddVectoredExceptionHandler(ULONG /*First*/, PVECTORED_EXCEPTION_HANDLER Handler) {
    if (!Handler)
        return nullptr;
    for (Fixup& f : g_fixups) {
        if (!f.used) {
            f.fn = Handler;
            f.used = true;
            return reinterpret_cast<HANDLE>(&f);
        }
    }
    return nullptr;
}

BOOL RemoveVectoredExceptionHandler(HANDLE Handle) {
    auto* f = static_cast<Fixup*>(Handle);
    if (!f || f < g_fixups || f >= g_fixups + kMaxFixups || !f->used)
        return FALSE;
    f->used = false;
    f->fn = nullptr;
    return TRUE;
}

}  // extern "C"