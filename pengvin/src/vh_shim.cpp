// SPDX-License-Identifier: GPL-3.0-or-later
// The ViceHook API Tenet-VI calls, over PengVIn's native mod HostApi.
//
//   scriptRegister* / scriptWait   fibers (fibers.cpp), pumped from the tick callback
//   nativeInit/Push64/Call         host->natives.invoke with a per-thread argument buffer;
//                                  the title's TEB stack bounds are published to the running
//                                  fiber's stack for the call (PvTebScope)
//   hookInstall/hookRemove         host->hooks.install_detour with the bytes Tenet verifies;
//                                  ids map back to targets for removal
//   getPadState                    host->input.pad_state, GameInput bits mapped onto the
//                                  XINPUT_GAMEPAD-style layout Tenet's constants expect
//   holdGamePad                    the mask is converted and consumed through on_gamepad;
//                                  the VH_PADMASK_* trigger/stick pseudo-bits are not
//                                  enforceable on this host yet (logged once). A hold that
//                                  stops being refreshed lapses after 500 ms, as ViceHook's
//                                  lapses when a caller stops calling.
//   drawRect/drawText              a normalized queue rendered on the overlay callback,
//                                  the official SDK header's pattern
//   getGameVersion                 host->title_timestamp (the PE timestamp Tenet gates on)
//   getGameImage                   host->title_base / title_image_size
//   logLine / memRead              host->log / host->memory.read
//   unloadHandlerRegister          run from the shutdown callback
#include "pv_shim.h"
#include "nativecaller.h"

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <math.h>
#include <mutex>
#include <set>
#include <vector>

static float to_unit(float v) { return v < -1.f ? -1.f : v > 1.f ? 1.f : v; }

// The three port hooks world.cpp exposes for the entry-hook adapters in pv below.
namespace world {
void portAskForPieces(uint8_t* entry);
void portNoteBadSound();
bool portSwapAtOnce();
}

namespace pv {

// ---- lifecycle ---------------------------------------------------------------------------------

namespace {
const pengvin_host_api_t* g_host = nullptr;
}

void shim_init(const pengvin_host_api_t* host, pengvin_mod_callbacks_t* /*callbacks*/) {
    g_host = host;
}

const pengvin_host_api_t* host() { return g_host; }

void log(const char* line) {
    const pengvin_host_api_t* h = g_host;
    if (!h || !h->log)
        return;
    const pengvin_utf8_t msg {reinterpret_cast<const uint8_t*>(line), strlen(line)};
    h->log(h->ctx, PENGVIN_LOG_INFO, msg);
}

void logf(const char* fmt, ...) {
    char line[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof line, fmt, args);
    va_end(args);
    log(line);
}

// ---- draw queue ----------------------------------------------------------------------------------

namespace {

struct DrawItem {
    bool is_text = false;
    bool is_line = false;
    float x = 0, y = 0, w = 0, h = 0;
    float x2 = 0, y2 = 0, thickness = 0;
    uint32_t rgba = 0;
    char text[128] = {0};
    int align = 0;
};

std::mutex g_draw_lock;
std::vector<DrawItem> g_pending;
std::vector<DrawItem> g_shown;

float clamp_scale(float scale) { return scale < .25f ? .25f : scale > 16.f ? 16.f : scale; }

// The overlay scale that draws text of `size` as wide as the host's text_scale does, the
// official pengvin_mod.hpp's text_scale.
float text_scale(const pengvin_overlay_t* surface, float size) {
    static const char sample[] = "The quick brown fox jumps over the lazy dog";
    const float want = 20.764f * size * surface->height;
    float scale = clamp_scale(size * surface->height / 16.f), best = scale,
          miss = INFINITY;
    for (int step = 0; step < 4; ++step) {
        float width = 0;
        const pengvin_utf8_t line {reinterpret_cast<const uint8_t*>(sample),
                                   sizeof sample - 1};
        surface->measure(surface->ctx, line, scale, &width, nullptr);
        if (!isfinite(width) || width <= 0)
            break;
        if (fabsf(width - want) < miss) {
            miss = fabsf(width - want);
            best = scale;
        }
        scale = clamp_scale(scale * want / width);
    }
    return best;
}

}  // namespace

void draw_rect(float x, float y, float w, float h, uint32_t rgba) {
    std::lock_guard<std::mutex> lock(g_draw_lock);
    DrawItem item;
    item.x = x; item.y = y; item.w = w; item.h = h; item.rgba = rgba;
    g_pending.push_back(item);
}

void draw_line(float x1, float y1, float x2, float y2, float width, uint32_t rgba) {
    std::lock_guard<std::mutex> lock(g_draw_lock);
    DrawItem item;
    item.is_line = true;
    item.x = x1; item.y = y1; item.x2 = x2; item.y2 = y2; item.thickness = width;
    item.rgba = rgba;
    g_pending.push_back(item);
}

void draw_text(const char* utf8, float x, float y, float size, uint32_t rgba, int align) {
    std::lock_guard<std::mutex> lock(g_draw_lock);
    DrawItem item;
    item.is_text = true;
    item.x = x; item.y = y; item.h = size; item.rgba = rgba; item.align = align;
    snprintf(item.text, sizeof item.text, "%s", utf8 ? utf8 : "");
    g_pending.push_back(item);
}

void swap_draw_queue() {
    std::lock_guard<std::mutex> lock(g_draw_lock);
    g_shown.swap(g_pending);
    g_pending.clear();
}

void render_draw_queue(const pengvin_overlay_t* surface) {
    if (!surface || !surface->rect || !surface->text || !surface->measure)
        return;
    const float vw = surface->width, vh = surface->height;
    if (!isfinite(vw) || !isfinite(vh) || vw <= 0 || vh <= 0)
        return;
    std::lock_guard<std::mutex> lock(g_draw_lock);
    for (const DrawItem& s : g_shown) {
        const float r = (s.rgba >> 24) & 0xFF, g = (s.rgba >> 16) & 0xFF,
                    b = (s.rgba >> 8) & 0xFF, a = s.rgba & 0xFF;
        if (s.is_line) {
            if (!surface->line)
                continue;
            // ViceHook's width is a fraction of the window's height; the overlay's thickness
            // is in its own pixels.
            surface->line(surface->ctx, s.x * vw, s.y * vh, s.x2 * vw, s.y2 * vh,
                          s.thickness * vh, r / 255.f, g / 255.f, b / 255.f, a / 255.f);
            continue;
        }
        if (!s.is_text) {
            surface->rect(surface->ctx, s.x * vw, s.y * vh, s.w * vw, s.h * vh,
                          r / 255.f, g / 255.f, b / 255.f, a / 255.f, 0);
            continue;
        }
        const float scale = text_scale(surface, s.h);
        const pengvin_utf8_t line {reinterpret_cast<const uint8_t*>(s.text),
                                   strlen(s.text)};
        surface->text(surface->ctx, s.x * vw, s.y * vh, line, scale,
                      r / 255.f, g / 255.f, b / 255.f, a / 255.f, s.align);
    }
}

// ---- input -----------------------------------------------------------------------------------------

namespace {

KeyboardHandler g_key_handler = nullptr;
bool g_key_was[256] = {};

std::atomic<uint32_t> g_hold_gameinput {0};
std::atomic<uint64_t> g_hold_ms {0};
std::atomic<bool> g_padmask_warned {false};

// Tenet/ViceHook bit layout -> GameInput bits.
uint32_t tenet_to_gameinput(uint32_t mask) {
    static const struct {
        uint32_t from;
        uint32_t to;
    } kMap[] = {
        {0x0001u, PENGVIN_PAD_DPAD_UP},     {0x0002u, PENGVIN_PAD_DPAD_DOWN},
        {0x0004u, PENGVIN_PAD_DPAD_LEFT},   {0x0008u, PENGVIN_PAD_DPAD_RIGHT},
        {0x0010u, PENGVIN_PAD_MENU},        {0x0020u, PENGVIN_PAD_VIEW},
        {0x0040u, PENGVIN_PAD_LEFT_THUMB},  {0x0080u, PENGVIN_PAD_RIGHT_THUMB},
        {0x0100u, PENGVIN_PAD_LEFT_SHOULDER}, {0x0200u, PENGVIN_PAD_RIGHT_SHOULDER},
        {0x1000u, PENGVIN_PAD_A},           {0x2000u, PENGVIN_PAD_B},
        {0x4000u, PENGVIN_PAD_X},           {0x8000u, PENGVIN_PAD_Y},
    };
    uint32_t out = 0;
    for (const auto& e : kMap)
        if (mask & e.from)
            out |= e.to;
    if (mask & (VH_PADMASK_LT | VH_PADMASK_RT | VH_PADMASK_LEFT_STICK | VH_PADMASK_RIGHT_STICK))
        note_padmask_limit();
    return out;
}

}  // namespace

void note_padmask_limit() {
    if (!g_padmask_warned.exchange(true))
        log("holdGamePad: trigger and stick holds are not enforced on PengVIn yet; the button "
            "bits are");
}

void set_key_handler(KeyboardHandler handler) { g_key_handler = handler; }

void clear_key_handler(KeyboardHandler handler) {
    if (g_key_handler == handler)
        g_key_handler = nullptr;
}

void set_hold_mask(uint32_t tenet_mask) {
    g_hold_gameinput.store(tenet_to_gameinput(tenet_mask));
    g_hold_ms.store(GetTickCount64());
}

bool key_event(uint8_t vk, bool down, uint16_t repeats, uint8_t /*modifiers*/) {
    KeyboardHandler handler = g_key_handler;
    if (!handler || vk >= 256)
        return false;
    const bool was = g_key_was[vk];
    g_key_was[vk] = down;
    // The host does not hand scan codes or the alt state; Tenet's handler reads only the key
    // and the up edge.
    handler(static_cast<DWORD>(vk), repeats, 0, FALSE, FALSE, was, down ? FALSE : TRUE);
    return false;  // the key reaches the title, as with ViceHook's handlers
}

uint32_t gamepad_event(uint32_t /*slot*/, bool /*connected*/, pengvin_pad_t* /*pad*/) {
    const uint32_t held = g_hold_gameinput.load();
    if (!held)
        return 0;
    // A hold that stops being refreshed lapses (ViceHook gives it back when a caller stops
    // calling); 500 ms covers frames slower than a rewind's.
    if (GetTickCount64() - g_hold_ms.load() > 500)
        return 0;
    return held;
}

// ---- natives ------------------------------------------------------------------------------------------

namespace {

thread_local uint64_t g_native_hash = 0;
thread_local std::vector<uint64_t> g_native_args;
thread_local uint64_t g_native_results[16];

std::mutex g_warn_lock;
std::set<uint64_t> g_warned;

void warn_native_once(uint64_t hash) {
    std::lock_guard<std::mutex> lock(g_warn_lock);
    if (g_warned.size() < 512 && !g_warned.count(hash)) {
        g_warned.insert(hash);
        logf("native %016llX failed; calls to it return nothing",
             static_cast<unsigned long long>(hash));
    }
}

}  // namespace

void native_begin(uint64_t hash) {
    g_native_hash = hash;
    g_native_args.clear();
}

void native_push(uint64_t cell) {
    if (g_native_args.size() < 32)
        g_native_args.push_back(cell);
}

uint64_t* native_call() {
    memset(g_native_results, 0, sizeof g_native_results);
    const pengvin_host_api_t* h = g_host;
    if (!h || !g_native_hash || !h->natives.invoke)
        return g_native_results;
    uintptr_t low = 0, high = 0;
    fiber_stack(&low, &high);
    // A title __chkstk on the fiber's stack must probe the fiber's bounds, not the thread's.
    const PvTebScope teb(low, high);
    // PengVIn recovers faults of its own native calls; a guard here would longjmp out of one.
    const PvUnguarded ung;
    const bool ok = h->natives.invoke(g_native_hash, g_native_args.data(),
                                      g_native_args.size(), g_native_results, 16);
    if (!ok)
        warn_native_once(g_native_hash);
    g_native_args.clear();
    return g_native_results;
}

// ---- hooks ------------------------------------------------------------------------------------------------

namespace {

struct HookRec {
    uintptr_t target = 0;
    uintptr_t trampoline = 0;
    uint64_t handle = 0;
    bool entry_hook = false;
};
std::mutex g_hooks_lock;
std::vector<HookRec> g_hooks;
int g_next_hook_id = 1;

const char* hook_reason(uint32_t code) {
    switch (code) {
        case PENGVIN_HOOK_OK: return "ok";
        case PENGVIN_HOOK_INVALID: return "invalid target or detour";
        case PENGVIN_HOOK_BYTES_DIFFER:
            return "bytes differ: the function is patched by another mod, or another build";
        case PENGVIN_HOOK_UNSUPPORTED: return "the first instructions cannot be moved";
        case PENGVIN_HOOK_NO_MEMORY: return "no memory within reach of the target";
        case PENGVIN_HOOK_BUSY: return "busy";
        case PENGVIN_HOOK_TAKEN: return "taken: another mod holds the function";
        case PENGVIN_HOOK_NOT_FOUND: return "not found";
        default: return "unknown";
    }
}

// ---- entry-hook adapters ----------------------------------------------------------------------------
//
// Three of Tenet's hooks are pure wrappers: they always call the original and add a recording
// or an argument fix-up around it, so an entry hook says the same thing — before and after see
// (and may change) the registers, and the function runs either way. The hooks that skip the
// original while rewinding (smoke spawn, explosion update, fire check) need a real detour and
// stay off until the engine can move their prologues; the optional pose-job and post-pass
// wrappers stay off too — their recording is tied to poses' internal state, for little over
// the working pose pass.

// timeline.h's isDirection: three finite numbers that point somewhere real.
bool port_is_direction(const float* v) {
    return v && std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]) &&
           v[0] * v[0] + v[1] * v[1] + v[2] * v[2] > 1e-6f;
}

// kSpeakers (world.cpp's onSpeakers): a direction that is not one gets a safe one.
extern "C" void entry_speakers(uintptr_t /*user*/, pengvin_regs_t* regs) {
    const float* const from = reinterpret_cast<const float*>(regs->rdx);
    if (!port_is_direction(from)) {
        world::portNoteBadSound();
        alignas(16) static const float ahead[4] = {0, 1, 0, 0};
        regs->rdx = reinterpret_cast<uint64_t>(ahead);
    }
}

// kStandInFade (onStandInFade): cars made again fade in whole while the swap is at once.
extern "C" void entry_stand_in_fade(uintptr_t /*user*/, pengvin_regs_t* regs) {
    if (world::portSwapAtOnce()) {
        float* const fade = reinterpret_cast<float*>(regs->rdx);
        if (fade)
            fade[1] = 1.0f;
    }
}

// kPieceUpdate (onPieceUpdate): after the original says a piece is alive, ask for it. A stack,
// not one slot: the game may update pieces within a piece update.
thread_local std::vector<uint8_t*> t_piece_entries;
extern "C" void entry_piece_before(uintptr_t /*user*/, pengvin_regs_t* regs) {
    t_piece_entries.push_back(reinterpret_cast<uint8_t*>(regs->rcx));
}
extern "C" void entry_piece_after(uintptr_t /*user*/, pengvin_regs_t* regs) {
    if (t_piece_entries.empty())
        return;
    uint8_t* const entry = t_piece_entries.back();
    t_piece_entries.pop_back();
    if (entry && (regs->rax & 1))
        world::portAskForPieces(entry);
}

// Each spec's prefix ends where an instruction does — stage_entry wants whole instructions,
// and Tenet's 12-byte signatures run past the boundary (that is exactly why the detour engine
// calls these targets unsupported).
struct EntrySpec {
    uintptr_t rva;
    const uint8_t* expected;
    size_t expected_len;
    pengvin_hook_callback_fn before;
    pengvin_hook_callback_fn after;
};

const uint8_t kSpeakersPrefix[] = {0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x20, 0x01, 0x00, 0x00};
const uint8_t kPieceUpdatePrefix[] = {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x38};
const uint8_t kStandInFadePrefix[] = {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x68};

const EntrySpec kEntrySpecs[] = {
    {0x1B330, kSpeakersPrefix, sizeof kSpeakersPrefix, entry_speakers, nullptr},
    {0x50225D0, kPieceUpdatePrefix, sizeof kPieceUpdatePrefix, entry_piece_before, entry_piece_after},
    {0xA9A070, kStandInFadePrefix, sizeof kStandInFadePrefix, entry_stand_in_fade, nullptr},
};

uint64_t g_entry_gate = 1;  // stage_entry's gate: at 0 the callbacks are not called

}  // namespace

// The shared detour chain (ABI 1.6): several mods may hook one function, the newest runs
// first and its original calls the one before it. The older exclusive install_detour would
// hold the function alone and refuse every other mod -- the docs say to use it only on
// ABI 1.5 and before.
int hook_install(void* target, void* detour, void** original, const void* expected,
                 int expected_size) {
    const pengvin_host_api_t* h = g_host;
    if (!h || !h->detours.install || !target || !detour)
        return -1;
    pengvin_detour_desc_t desc {};
    desc.size = sizeof desc;
    desc.flags = 0;
    desc.target = reinterpret_cast<uintptr_t>(target);
    desc.expected = expected ? static_cast<const uint8_t*>(expected) : nullptr;
    desc.expected_len = expected_size > 0 ? static_cast<size_t>(expected_size) : 0;
    desc.detour = reinterpret_cast<uintptr_t>(detour);
    uintptr_t trampoline = 0;
    desc.out_original = &trampoline;
    uint64_t handle = 0;
    // PengVIn recovers faults of its own calls; a guard here would longjmp out of one.
    const PvUnguarded ung;
    const uint32_t answer = h->detours.install(h->detours.ctx, &desc, &handle);
    if (answer != PENGVIN_HOOK_OK || !trampoline) {
        // A target the engine cannot move may still take an entry hook when Tenet's detour is
        // a pure wrapper (always calls the original): the adapters above say the same thing.
        if (answer == PENGVIN_HOOK_UNSUPPORTED && h->hooks.stage_entry) {
            const uintptr_t rva = reinterpret_cast<uintptr_t>(target) - h->title_base;
            for (const EntrySpec& spec : kEntrySpecs) {
                if (spec.rva != rva)
                    continue;
                const bool staged = h->hooks.stage_entry(
                    h->hooks.ctx, reinterpret_cast<uintptr_t>(target), spec.expected,
                    spec.expected_len, spec.before, spec.after, 0, &g_entry_gate);
                if (!staged) {
                    logf("hook refused at game+0x%llX: the entry hook was refused too (code %u); the feature self-disables",
                         static_cast<unsigned long long>(rva), answer);
                    return -1;
                }
                logf("hook game+0x%llX runs as an entry hook (the detour engine cannot move its first instructions)",
                     static_cast<unsigned long long>(rva));
                std::lock_guard<std::mutex> lock(g_hooks_lock);
                g_hooks.push_back(HookRec {reinterpret_cast<uintptr_t>(target), 0, 0, true});
                if (original)
                    *original = nullptr;  // the wrapper detour stays unused; nothing calls it
                return g_next_hook_id++;
            }
        }
        logf("hook refused at game+0x%llX: %s (code %u); the feature self-disables",
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(target) - h->title_base),
             hook_reason(answer), answer);
        return -1;
    }
    {
        std::lock_guard<std::mutex> lock(g_hooks_lock);
        g_hooks.push_back(HookRec {reinterpret_cast<uintptr_t>(target), trampoline, handle});
        if (original)
            *original = reinterpret_cast<void*>(trampoline);
        return g_next_hook_id++;
    }
}

bool hook_remove(int id) {
    const pengvin_host_api_t* h = g_host;
    if (!h || !h->detours.remove || id <= 0)
        return false;
    std::lock_guard<std::mutex> lock(g_hooks_lock);
    const size_t index = static_cast<size_t>(id - 1);
    if (index >= g_hooks.size())
        return false;
    if (g_hooks[index].entry_hook) {
        // The host cannot unstage an entry hook; it lives as long as the title does.
        g_hooks.erase(g_hooks.begin() + static_cast<long>(index));
        return true;
    }
    const uint32_t answer = h->detours.remove(h->detours.ctx, g_hooks[index].handle);
    if (answer == PENGVIN_HOOK_OK)
        g_hooks.erase(g_hooks.begin() + static_cast<long>(index));
    return answer == PENGVIN_HOOK_OK;
}

// ---- unload handlers ------------------------------------------------------------------------------------------

namespace {
std::vector<void (*)()> g_unload;
}

void add_unload_handler(void (*handler)()) {
    if (handler)
        g_unload.push_back(handler);
}

void run_unload_handlers() {
    for (void (*fn)() : g_unload) {
        try {
            fn();
        } catch (...) {
            log("an unload handler threw");
        }
    }
    g_unload.clear();
}

}  // namespace pv

// ---- the ViceHook API ------------------------------------------------------------------------------------

extern "C" {

void scriptRegister(HMODULE module, void (*main)()) {
    if (!pv::spawn_fiber(module, main))
        pv::log("scriptRegister was refused: the fiber limit is reached");
}

void scriptUnregister(HMODULE module) { pv::cancel_fibers(module); }

void scriptRegisterAdditionalThread(HMODULE module, void (*main)()) {
    if (!pv::spawn_fiber(module, main))
        pv::log("scriptRegisterAdditionalThread was refused: the fiber limit is reached");
}

void scriptWait(DWORD ms) { pv::fiber_wait(ms); }

void nativeInit(uint64_t id) { pv::native_begin(id); }

void nativePush64(uint64_t cell) { pv::native_push(cell); }

uint64_t* nativeCall() { return pv::native_call(); }

BOOL nativeExists(uint64_t id) {
    const pengvin_host_api_t* h = pv::host();
    return h && h->natives.exists && h->natives.exists(id) ? TRUE : FALSE;
}

void keyboardHandlerRegister(KeyboardHandler handler) {
    // Tenet-VI registers one handler; a second replaces it, as ViceHook's stack would for its
    // single registration.
    pv::set_key_handler(handler);
}

void keyboardHandlerUnregister(KeyboardHandler handler) { pv::clear_key_handler(handler); }

BOOL getPadState(VhPad* out) {
    if (!out)
        return FALSE;
    memset(out, 0, sizeof *out);
    const pengvin_host_api_t* h = pv::host();
    if (!h || !h->input.pad_state)
        return FALSE;
    pengvin_pad_t pad {};
    if (!h->input.pad_state(0, &pad))
        return FALSE;
    static const struct {
        uint32_t from;
        uint16_t to;
    } kBits[] = {
        {PENGVIN_PAD_DPAD_UP, 0x0001},      {PENGVIN_PAD_DPAD_DOWN, 0x0002},
        {PENGVIN_PAD_DPAD_LEFT, 0x0004},    {PENGVIN_PAD_DPAD_RIGHT, 0x0008},
        {PENGVIN_PAD_MENU, 0x0010},         {PENGVIN_PAD_VIEW, 0x0020},
        {PENGVIN_PAD_LEFT_THUMB, 0x0040},   {PENGVIN_PAD_RIGHT_THUMB, 0x0080},
        {PENGVIN_PAD_LEFT_SHOULDER, 0x0100}, {PENGVIN_PAD_RIGHT_SHOULDER, 0x0200},
        {PENGVIN_PAD_A, 0x1000},            {PENGVIN_PAD_B, 0x2000},
        {PENGVIN_PAD_X, 0x4000},            {PENGVIN_PAD_Y, 0x8000},
    };
    WORD buttons = 0;
    for (const auto& b : kBits)
        if (pad.buttons & b.from)
            buttons |= b.to;
    out->buttons = buttons;
    out->leftTrigger = static_cast<BYTE>(to_unit(pad.left_trigger) >= 0.f
                                             ? pad.left_trigger * 255.f
                                             : 0.f);
    out->rightTrigger = static_cast<BYTE>(pad.right_trigger >= 0.f ? pad.right_trigger * 255.f
                                                                    : 0.f);
    // Sticks: -32768..32767 with up and right positive, as ViceHook merges them.
    out->thumbLX = static_cast<SHORT>(to_unit(pad.left_x) * 32767.f);
    out->thumbLY = static_cast<SHORT>(to_unit(pad.left_y) * 32767.f);
    out->thumbRX = static_cast<SHORT>(to_unit(pad.right_x) * 32767.f);
    out->thumbRY = static_cast<SHORT>(to_unit(pad.right_y) * 32767.f);
    return TRUE;
}

int getPadKind() {
    const pengvin_host_api_t* h = pv::host();
    if (!h || !h->input.pad_vendor)
        return 0;
    const pengvin_pad_vendor_t vendor = h->input.pad_vendor(0);
    if (vendor == PENGVIN_PAD_VENDOR_XBOX)
        return VH_PAD_XBOX;
    if (vendor == PENGVIN_PAD_VENDOR_PLAYSTATION)
        return VH_PAD_PLAYSTATION;
    return vendor == PENGVIN_PAD_VENDOR_GENERIC ? 0 : VH_PAD_OTHER;
}

BOOL holdGamePad(HMODULE /*module*/, const char* /*owner*/, uint32_t mask) {
    if (!mask)
        return FALSE;
    pv::set_hold_mask(mask);
    return TRUE;
}

void drawRect(float x, float y, float w, float h, uint32_t rgba) { pv::draw_rect(x, y, w, h, rgba); }

void drawLine(float x1, float y1, float x2, float y2, float width, uint32_t rgba) {
    pv::draw_line(x1, y1, x2, y2, width, rgba);
}

void drawText(const char* utf8, float x, float y, float size, uint32_t rgba, int align) {
    pv::draw_text(utf8, x, y, size, rgba, align);
}

// ---- The ViceHook internals this port does not have yet ------------------------------------------
//
// Each answers the way the upstream treats "this build lacks it", so Tenet-VI degrades on its
// own and the log says why once. Tenet's own pool reader (world::around) is the primary path
// for the world enumeration; these are its fallbacks.

namespace {
std::atomic<bool> g_world_warned {false};
std::atomic<bool> g_field_warned {false};
}  // namespace

int worldGetAll(int /*kind*/, Entity* /*out*/, int /*cap*/) {
    if (!g_world_warned.exchange(true))
        pv::log("worldGetAll is not available on the PengVIn port; the plugin's own pool "
                "reader is the path in use");
    return -1;
}

BOOL poolCapacity(int /*kind*/, int* /*used*/, int* /*max*/) { return FALSE; }

// ---- spawn: create and wait ---------------------------------------------------------------------
//
// ViceHook's spawn* create the entity asynchronously and wait a few frames for it (SDK: "only
// from a script fiber, as it calls scriptWait"; FALSE when the game refused it or the build is
// unknown). The port follows the same recipe, read off ViceHook's binary (spawnVehicle/spawnPed/
// spawnObject, tokenFor, finishTask) and pandamart's shopcruise.rs, which does the identical
// dance in readable Rust:
//
//   1. the script type token — the Task<T> type of the result — is found by walking this
//      thread's script frames to the innermost non-engine frame's program (version 111 at
//      +0x18) and scanning its type table (count at prog+0x144, 24-byte entries at
//      *[prog+0x148], type hashes at record+0x10);
//   2. the game's VI_CREATE_*_ASYNC native is invoked with the very cells ViceHook passes — the
//      last cell is the token — and returns a task handle, 0 when the game refused;
//   3. the task is pinned to the script thread (title+0x381a110; holder[0] low word says yes),
//      polled for a status byte at +0x12 — 5 done, 6 or 7 refused — the entity pair read at
//      +0x28/+0x30, verified with DOES_ENTITY_EXIST, then unpinned (title+0x205d410);
//   4. up to 300 polls of one fiber yield each (~5 s), then the spawn gives up and Tenet asks
//      again on a later pass.
//
// Cell layouts are ViceHook's own: vehicle 14 cells with the constants 0xffffffff00000000,
// 0x10100 and -1.0; ped 14 cells carrying the 0xff0f0403/1 pair; object 11 cells without a
// heading. Positions pack as pandamart's place() does: x|y<<32 in one cell, z in the next.
// The RVAs gate on the build like every other RVA here — a wrong build fails the task poll and
// degrades to FALSE, never to a crash.

namespace {

constexpr uint64_t kCreateVehicle = 0xE964952958DEF7B3ull;  // VEHICLE::_CREATE_VEHICLE_FROM_SETUP_ASYNC
constexpr uint64_t kCreatePed = 0x84FAC91ED5FE7B56ull;      // VI_CREATE_PED_ASYNC
constexpr uint64_t kCreateObject = 0xB5D931480F975EE7ull;   // VI_CREATE_OBJECT_ASYNC
constexpr uint64_t kDoesEntityExist = 0xD1F0E9882BD42914ull;
constexpr uint64_t kTaskTypeVehicle = 0xB160382E3F59FF92ull;  // the script's Task<Vehicle> type
constexpr uint64_t kTaskTypePed = 0x50C400F33D4A0D55ull;
constexpr uint64_t kTaskTypeObject = 0x5A67CA801EB43EC7ull;
constexpr uintptr_t kTaskPinRva = 0x381a110;
constexpr uintptr_t kTaskUnpinRva = 0x205d410;
constexpr int kSpawnPolls = 300;

std::atomic<bool> g_token_warned {false};
std::atomic<bool> g_pin_warned {false};
std::atomic<bool> g_refused_warned {false};
std::atomic<bool> g_timeout_warned {false};
std::atomic<bool> g_offfiber_warned {false};

// Outfit-collection natives (game hashes; the port's natives.h names only a couple of these).
constexpr uint64_t kRequestOutfitCollection   = 0xF3C87E2F9F2FF6B1ull;  // MISC::_REQUEST_OUTFIT_COLLECTION
constexpr uint64_t kCopyPedOutfitToCollection = 0xB50C7619AE6B8700ull;  // MISC::_COPY_PED_OUTFIT_TO_COLLECTION
constexpr uint64_t kReleaseOutfitCollection   = 0x8D7FC24751107432ull;  // MISC::_RELEASE_OUTFIT_COLLECTION
constexpr uint64_t kForceApplyOutfit          = 0x445E49C55E96BD9Eull;  // MISC::_FORCE_APPLY_OUTFIT_FROM_COLLECTION_TO_PED
constexpr uint64_t kForceApplyOutfitOverrides = 0xE8D8030504D180D3ull;  // MISC::_FORCE_APPLY_OUTFIT_AND_OVERRIDES_FROM_COLLECTION_TO_PED
std::atomic<bool> g_outfit_warned{false};
std::atomic<bool> g_outfit_apply_logged{false};
std::atomic<bool> g_outfit_load_logged{false};

// The collection load is not a native: it is the game function the collection-load script task
// ends in, and both ViceHook and VISE call it directly (guarded). VISE's 1.0.2.1 profile locates
// it by this signature (?? = wildcard). The port anchors on the exact 17-byte prefix with the
// host's find_pattern and then verifies the whole signature, so a build that does not match simply
// never confirms and the dressing stays off — never a call to a wrong address.
constexpr uint8_t kOutfitLoadAnchor[] = {
    0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x98, 0x00, 0x00, 0x00, 0x89, 0xCE, 0x48,
    0x8D, 0x0D,
};
constexpr uint8_t kOutfitLoadSig[] = {
    0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x98, 0x00, 0x00, 0x00, 0x89, 0xCE, 0x48,
    0x8D, 0x0D,                              // push r14/rsi/rdi/rbx; sub rsp,98; mov esi,ecx; lea
    0x00, 0x00, 0x00, 0x00,                  //   rcx,[rip+..]          (wildcard)
    0x4D, 0x89, 0xCE, 0x4C, 0x89, 0xC7, 0x89, 0xD3, 0xE8,  // mov r14,r9; mov r?,r8; mov ebx,edx; call
    0x00, 0x00, 0x00, 0x00,                  // call rel32              (wildcard)
    0x89, 0xF1, 0xE8,                        // mov ecx,esi; call
    0x00, 0x00, 0x00, 0x00,                  // call rel32              (wildcard)
    0x48, 0x85, 0xC0, 0x74,                  // test rax,rax; je
    0x00,                                    // je rel8                 (wildcard)
    0x80, 0x78, 0x7B, 0x01,                  // cmp byte ptr [rax+7B],1
};
constexpr uint8_t kOutfitLoadMask[] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF,
    0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF,
    0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF, 0xFF,
    0x00,
    0xFF, 0xFF, 0xFF, 0xFF,
};
static_assert(sizeof kOutfitLoadAnchor == 17, "anchor is the signature's exact prefix");
static_assert(sizeof kOutfitLoadSig == 50, "signature length");
static_assert(sizeof kOutfitLoadMask == 50, "mask parallels the signature");
constexpr size_t kOutfitLoadLen = sizeof kOutfitLoadSig;

bool outfit_load_matches(uintptr_t at, const pengvin_host_api_t* h) {
    uint8_t buf[kOutfitLoadLen] = {0};
    if (!h->memory.read || !h->memory.read(at, buf, kOutfitLoadLen))
        return false;
    for (size_t i = 0; i < kOutfitLoadLen; i++)
        if (kOutfitLoadMask[i] && buf[i] != kOutfitLoadSig[i])
            return false;
    return true;
}

uintptr_t find_outfit_load_fn(const pengvin_host_api_t* h) {
    static uintptr_t cached = 0;
    static int state = 0;  // 0 untried, 1 found, 2 confirmed absent
    if (state == 1)
        return cached;
    if (state == 2)
        return 0;
    state = 2;
    if (!h || !h->memory.find_pattern || !h->memory.read || !h->title_image_size)
        return 0;
    const pengvin_utf8_t pat{static_cast<const uint8_t*>(kOutfitLoadAnchor),
                             sizeof kOutfitLoadAnchor};
    const uintptr_t end = h->title_base + h->title_image_size;
    uintptr_t p = h->title_base;
    for (int attempt = 0; attempt < 512; attempt++) {
        if (p + sizeof kOutfitLoadAnchor > end)
            break;
        p = h->memory.find_pattern(p, static_cast<size_t>(end - p), pat);
        if (!p || p + sizeof kOutfitLoadAnchor > end)
            break;
        if (outfit_load_matches(p, h)) {
            cached = p;
            state = 1;
            return p;
        }
        p += 1;  // an anchor false positive: keep looking for the next hit
    }
    if (!g_outfit_warned.exchange(true))
        pv::log("outfit: the collection-load signature was not confirmed in this game build; "
                "dressed copies stay off (the force-apply alone is accepted but does not dress)");
    return 0;
}

// Calls the load function: (collection, owner = 6, on_loaded, on_failed). The two callbacks are
// 32-byte delegates the game copies; all-zero means none. A host Win64 call, so PvUnguarded (PengVIn
// recovers its own faults) and PvTebScope (re-publish the fiber bounds for __chkstk), exactly like
// the spawn pin/unpin calls. Returns whether the game took the request.
bool outfit_load_collection(uint32_t collection) {
    const pengvin_host_api_t* h = pv::host();
    const uintptr_t fn = find_outfit_load_fn(h);
    if (!fn || !h->memory.call_win64)
        return false;
    uintptr_t low = 0, high = 0;
    pv::fiber_stack(&low, &high);
    alignas(32) uint8_t on_loaded[32] = {0};
    alignas(32) uint8_t on_failed[32] = {0};
    uint64_t args[4] = {collection, 6,
                        static_cast<uint64_t>(reinterpret_cast<uintptr_t>(on_loaded)),
                        static_cast<uint64_t>(reinterpret_cast<uintptr_t>(on_failed))};
    uint64_t rax = 0;
    uint32_t signal = 0;
    bool ok = false;
    {
        const PvUnguarded ung;
        const PvTebScope teb(low, high);
        ok = h->memory.call_win64(fn, args, 4, &rax, &signal);
    }
    if (!ok || signal != 0) {
        if (!g_outfit_warned.exchange(true))
            pv::logf("outfit: the collection-load call faulted (signal %u); dressed copies stay off",
                     signal);
        return false;
    }
    return (rax & 0xff) != 0;
}

uint64_t f32bits(float v) {
    uint32_t u = 0;
    memcpy(&u, &v, 4);
    return u;
}

bool rd_mem(const pengvin_host_api_t* h, uintptr_t addr, void* out, size_t len) {
    return h && h->memory.read && addr != 0 && h->memory.read(addr, static_cast<uint8_t*>(out), len);
}

uint64_t rd64(const pengvin_host_api_t* h, uintptr_t addr) {
    uint64_t v = 0;
    return rd_mem(h, addr, &v, 8) ? v : 0;
}

// The script type token for a type hash: ViceHook's tokenFor by way of pandamart's
// program()/types(). Frames are 56 bytes: +0x08 the program, +0x18 locals (0 on engine
// frames); the thread's frame base/current at script thread +0x40/+0x48.
uint32_t task_token(const pengvin_host_api_t* h, uint64_t type_hash) {
    if (!h || !h->memory.title_tls_block)
        return 0;
    const uintptr_t block = h->memory.title_tls_block();
    const uintptr_t thread = block ? rd64(h, block + 0x1478) : 0;  // the calling thread's script thread
    if (!thread)
        return 0;
    uint8_t head[0x60] = {0};
    if (!rd_mem(h, thread, head, sizeof head))
        return 0;
    uintptr_t base = 0, cur = 0;
    memcpy(&base, head + 0x40, 8);
    memcpy(&cur, head + 0x48, 8);
    for (int i = 0; i < 64 && cur != 0 && cur >= base; i++) {
        uint8_t fr[0x20] = {0};
        if (!rd_mem(h, cur, fr, sizeof fr))
            return 0;
        uint64_t locals = 0, prog = 0;
        memcpy(&locals, fr + 0x18, 8);
        memcpy(&prog, fr + 0x08, 8);
        if (!locals) {
            cur -= 56;  // an engine frame: keep walking down
            continue;
        }
        uint16_t version = 0;
        if (!rd_mem(h, prog + 0x18, &version, 2) || version != 111)
            return 0;  // pandamart gives up at the first non-engine frame's program
        uint32_t count = 0;
        {
            uint32_t c = 0;
            if (!rd_mem(h, prog + 0x144, &c, 4))
                return 0;
            count = c > 256 ? 256u : c;
        }
        const uintptr_t tab = rd64(h, prog + 0x148);
        if (!count || !tab)
            return 0;
        std::vector<uint8_t> entries(static_cast<size_t>(count) * 24);
        if (!rd_mem(h, tab, entries.data(), entries.size()))
            return 0;
        for (uint32_t e = 0; e < count; e++) {
            const uint8_t* const ent = entries.data() + static_cast<size_t>(e) * 24;
            uint64_t m = 0;
            uint32_t first = 0, end = 0;
            memcpy(&m, ent, 8);
            memcpy(&first, ent + 16, 4);
            memcpy(&end, ent + 20, 4);
            if (end <= first || end - first > 20000)
                continue;
            const uintptr_t recs = rd64(h, m + 0x30);
            if (!recs)
                continue;
            std::vector<uint8_t> all(static_cast<size_t>(end - first) * 0x88);
            if (!rd_mem(h, recs, all.data(), all.size()))
                continue;
            for (uint32_t k = 0; k < end - first; k++) {
                uint64_t hash = 0;
                memcpy(&hash, all.data() + static_cast<size_t>(k) * 0x88 + 0x10, 8);
                if (hash == type_hash)
                    return first + k;
            }
        }
        return 0;
    }
    return 0;
}

// One create-and-wait cycle: token, async create, pin, poll, verify, unpin.
//
// SPAWN IS LIVE (g_spawn_live = true) on the per-call TEB fix. Root cause of the old crash: the
// title's __chkstk (0x145647177) probes gs:0x10 and, when the frame would cross the published
// StackLimit, walks the pages below it. A single PvTebScope spanning the poll's yield went stale —
// the tick's drain republishes the thread's home bounds, so a fiber resuming under them ran
// __chkstk with gs:0x10 in a different stack region than its own rsp and walked into a guard page.
// The fix: every title call in the fiber re-publishes the FIBER's bounds in a scope that dies on
// the next line (each fiber is self-correcting on every resume, whatever the drain did between),
// and the drain republishes the thread's home bounds before the unpin. With gs:0x10 matching the
// stack each call runs on, __chkstk sees target >= gs:0x10 and skips the walk.
bool g_spawn_live = true;

std::mutex g_unpin_lock;
std::vector<uint64_t*> g_unpin_queue;  // holders awaiting a deferred unpin; the queue owns them
std::atomic<uint32_t> g_spawn_n{0};

void enqueue_unpin(uint64_t* holder) {
    std::lock_guard<std::mutex> lock(g_unpin_lock);
    g_unpin_queue.push_back(holder);
}

// DIAGNOSTIC: verify the TEB actually holds the fiber's bounds (gs:0x10 == low) at each title
// call. This is the exact value a title __chkstk probes; a MISMATCH here is the old crash. The
// last "teb diag" line before a crash names the call and the TEB it ran under.
void diag_teb(const char* stage, uint32_t n, uintptr_t low) {
    static std::atomic<int> emitted{0};
    if (emitted.load() > 60)
        return;  // cap the whole diagnostic so a long session stays readable
    const uintptr_t got = pv::teb_stack_limit_now();
    const bool ok = low != 0 && got == low;
    pv::logf("teb diag: spawn#%u %s — gs:0x10=%llx want=%llx %s", n, stage,
             (unsigned long long)got, (unsigned long long)low, ok ? "ok" : "MISMATCH");
    emitted.fetch_add(1);
}

bool spawn_create_wait(uint64_t create_hash, uint64_t type_hash, uint64_t* cells, size_t argc,
                       Entity* out) {
    const pengvin_host_api_t* h = pv::host();
    if (!h || !out || !h->natives.invoke || !h->memory.read || !h->memory.call_win64)
        return false;
    if (!g_spawn_live) {
        static std::atomic<bool> warned{false};
        if (!warned.exchange(true))
            pv::log("spawning is dormant on the PengVIn port; reborn cars, peds and ghosts stay out");
        return false;
    }
    const uint32_t n = ++g_spawn_n;
    const bool trace = n <= 2;  // the first spawns trace every stage; the rest stay quiet
    const uint32_t token = task_token(h, type_hash);
    if (!token) {
        if (!g_token_warned.exchange(true))
            pv::log("spawn: no version-111 script frame on this thread, so the Task type token "
                    "was not found; reborn entities stay out this session");
        return false;
    }
    cells[argc - 1] = token;
    uintptr_t low = 0, high = 0;
    pv::fiber_stack(&low, &high);
    // PengVIn recovers faults of its own calls; a guard here would longjmp out of one.
    const PvUnguarded ung;
    uint64_t results[2] = {0, 0};
    // The title's __chkstk probes gs:0x10, so EVERY title call below re-publishes the FIBER's
    // bounds in a scope that dies before the next line. A scope spanning the poll's yield went
    // stale: the tick's drain republishes the thread's bounds, and a fiber resuming under them
    // walked __chkstk off its own stack (rsp in the fiber, gs:0x10 = the thread's). Republishing
    // per call makes each fiber self-correcting on every resume, whatever the drain did between.
    bool created;
    {
        const PvTebScope teb(low, high);
        diag_teb("create", n, low);
        created = h->natives.invoke(create_hash, cells, argc, results, 2);
    }
    if (!created || !results[0]) {
        if (!g_refused_warned.exchange(true))
            pv::log("spawn: the game refused the create (a pool is full or the model is not "
                    "loaded); Tenet asks again on a later pass");
        return false;
    }
    const uint64_t task = results[0];
    if (trace) pv::logf("spawn#%u: created, task %llx", n, (unsigned long long)task);
    const bool on_own_fiber = low != 0;  // fiber_stack zeroed both bounds outside one
    // Heap, not stack: the deferred unpin runs from the tick, long after this fiber's stack
    // (and this frame) is gone.
    uint64_t* holder = (uint64_t*)calloc(4, sizeof(uint64_t));
    if (!holder)
        return false;
    const uint64_t pin_args[2] = {reinterpret_cast<uint64_t>(holder), task};
    uint64_t pin_rax = 0;
    uint32_t pin_sig = 0;
    {
        const PvTebScope teb(low, high);
        diag_teb("pin", n, low);
        h->memory.call_win64(h->title_base + kTaskPinRva, pin_args, 2, &pin_rax, &pin_sig);
    }
    if ((holder[0] & 0xffffffffu) == 0) {
        free(holder);  // never pinned: nothing to unpin
        if (!g_pin_warned.exchange(true))
            pv::log("spawn: the task could not be pinned to the script thread; reborn entities "
                    "stay out this session");
        return false;
    }
    if (trace) pv::logf("spawn#%u: pinned", n);
    for (int i = 0; i < kSpawnPolls; i++) {
        uint8_t block[0x40] = {0};
        if (rd_mem(h, task, block, sizeof block)) {
            const uint8_t status = block[0x12];
            if (status == 5 || status == 6 || status == 7) {
                uint64_t a = 0, b = 0;
                memcpy(&a, block + 0x28, 8);
                memcpy(&b, block + 0x30, 8);
                if (trace) pv::logf("spawn#%u: task status %u, deferring the unpin", n, status);
                enqueue_unpin(holder);  // the tick unpins it, off this fiber's TEB
                uint64_t exist_args[2] = {a, b};
                uint64_t exist_res[1] = {0};
                bool exist_invoked = false;
                if ((a | b) != 0) {
                    const PvTebScope teb(low, high);
                    diag_teb("exists", n, low);
                    exist_invoked =
                        h->natives.invoke(kDoesEntityExist, exist_args, 2, exist_res, 1);
                }
                const bool alive = exist_invoked && (exist_res[0] & 0xff) != 0;
                if (trace) pv::logf("spawn#%u: entity alive=%d", n, (int)alive);
                if (alive) {
                    out->a = a;
                    out->b = b;
                    return true;
                }
                if (!g_refused_warned.exchange(true))
                    pv::logf("spawn: the task finished without an entity (status %u); Tenet asks "
                             "again on a later pass",
                             status);
                return false;
            }
        }
        // Let frames pass while the task runs. A script's usual home is this port's own
        // scheduler, whose yield is scriptWait's primitive (the host's fibers.wait only
        // covers host fibers — a spawn from makeCars would spin without yielding).
        bool yielded = false;
        if (on_own_fiber) {
            pv::fiber_wait(16);
            yielded = true;
        } else if (h->fibers.wait) {
            yielded = h->fibers.wait(h->fibers.ctx, 16);
        }
        if (!yielded && !g_offfiber_warned.exchange(true))
            pv::log("spawn: polled with no fiber to yield; the task may not complete");
    }
    if (trace) pv::logf("spawn#%u: timed out, deferring the unpin", n);
    enqueue_unpin(holder);  // the tick unpins it, off this fiber's TEB
    if (!g_timeout_warned.exchange(true))
        pv::log("spawn: the task did not finish within ~5 s; Tenet asks again on a later pass");
    return false;
}

}  // namespace

BOOL spawnObject(uint64_t modelKey, Vector3 pos, Object* out) {
    if (!out)
        return FALSE;
    uint64_t cells[11] = {
        modelKey,
        f32bits(pos.x) | (f32bits(pos.y) << 32),
        f32bits(pos.z),
        0, 1, 0, 0, 0, 0, 0,
        0,  // the type token, filled in by spawn_create_wait
    };
    return spawn_create_wait(kCreateObject, kTaskTypeObject, cells, 11, out) ? TRUE : FALSE;
}

BOOL spawnVehicle(uint64_t modelKey, Vector3 pos, float heading, Vehicle* out) {
    if (!out)
        return FALSE;
    uint64_t cells[14] = {
        modelKey, 0, 0, 0xffffffff00000000ull,
        f32bits(pos.x) | (f32bits(pos.y) << 32),
        f32bits(pos.z),
        f32bits(heading),
        0x10100ull, 0, 0, 0xbf80000000000000ull, 0, 0,
        0,  // the type token, filled in by spawn_create_wait
    };
    return spawn_create_wait(kCreateVehicle, kTaskTypeVehicle, cells, 14, out) ? TRUE : FALSE;
}

BOOL spawnPed(uint64_t modelKey, Vector3 pos, float heading, Ped* out) {
    if (!out)
        return FALSE;
    uint64_t cells[14] = {
        modelKey,
        f32bits(pos.x) | (f32bits(pos.y) << 32),
        f32bits(pos.z),
        f32bits(heading),
        1, 0, 1, 0, 0,
        0x00000000ff0f0403ull, 1,
        0, 0,
        0,  // the type token, filled in by spawn_create_wait
    };
    return spawn_create_wait(kCreatePed, kTaskTypePed, cells, 14, out) ? TRUE : FALSE;
}

// ---- Outfits (ViceHook API): the game's own collection natives, driven from a script fiber ----
// outfitSave copies what a ped wears into an outfit collection; outfitApply puts a saved collection
// on a ped; spawnPedOutfit is spawnPed + outfitApply. The game does the work; these only drive its
// natives (the mechanism ViceHook and VISE use). The apply step is the uncertain one: ViceHook waits
// for the game to load the collection through a loader it calls directly; here the force-apply
// natives are tried and the result logged, so one in-game run says whether a load step is missing.

uint32_t outfitSave(Ped ped) {
    if (!ped.valid())
        return 0;
    if (!nativeExists(kRequestOutfitCollection) || !nativeExists(kCopyPedOutfitToCollection)) {
        if (!g_outfit_warned.exchange(true))
            pv::log("outfit: this game build lacks the outfit-collection natives; the copies stay undressed");
        return 0;
    }
    const uint64_t raw = vh::invoke<uint64_t>(kRequestOutfitCollection);
    const uint32_t coll = static_cast<uint32_t>(raw & 0xFFFFFFFFull);
    if (coll == 0 || (coll & 0xFFFFu) == 0xFFFFu) {
        if (!g_outfit_warned.exchange(true))
            pv::logf("outfit: the game gave no collection for the look (raw %llx)",
                     static_cast<unsigned long long>(raw));
        return 0;
    }
    if (!vh::invoke<BOOL>(kCopyPedOutfitToCollection, ped, coll)) {
        vh::invoke<BOOL>(kReleaseOutfitCollection, coll);
        if (!g_outfit_warned.exchange(true))
            pv::log("outfit: the game refused to copy the ped's look into the collection");
        return 0;
    }
    return coll;
}

BOOL outfitApply(Ped ped, uint32_t outfit) {
    if (!ped.valid() || outfit == 0 || (outfit & 0xFFFFu) == 0xFFFFu)
        return FALSE;
    if (!nativeExists(kForceApplyOutfit)) {
        if (!g_outfit_warned.exchange(true))
            pv::log("outfit: this game build lacks the outfit-apply native; the copies stay undressed");
        return FALSE;
    }
    // The collection's look only goes on a ped once the game has loaded it. ViceHook waits for
    // that load through a loader it calls directly; the port calls the same game function (the one
    // the collection-load task ends in), guarded, then force-applies. If the build does not match
    // the signature the load is skipped and the copy stays as it was — never a wrong-address call.
    const bool loaded = outfit_load_collection(outfit);
    if (!g_outfit_load_logged.exchange(true))
        pv::logf("outfit: collection load - %s (collection %08x)",
                 loaded ? "the game took it" : "not taken, or not found in this build", outfit);
    const BOOL applied = vh::invoke<BOOL>(kForceApplyOutfit, outfit, 0, ped, 0);
    if (!g_outfit_apply_logged.exchange(true))
        pv::logf("outfit: dress-a-copy - the game %s the force-apply (collection %08x)",
                 applied ? "ACCEPTED" : "REFUSED", outfit);
    return applied;
}

void outfitRelease(uint32_t outfit) {
    if (outfit != 0 && (outfit & 0xFFFFu) != 0xFFFFu && nativeExists(kReleaseOutfitCollection))
        vh::invoke<BOOL>(kReleaseOutfitCollection, outfit);
}

BOOL spawnPedOutfit(uint64_t modelKey, Vector3 pos, float heading, uint32_t outfit, Ped* out) {
    return spawnPed(modelKey, pos, heading, out) && out && outfitApply(*out, outfit);
}

BOOL gameFieldGet(Entity /*e*/, const char* /*name*/, double* /*value*/) {
    if (!g_field_warned.exchange(true))
        pv::log("game fields are not available on the PengVIn port yet; the relationship and "
                "heat extras stay out (upstream lists them as not working either)");
    return FALSE;
}

BOOL gameFieldSet(Entity /*e*/, const char* /*name*/, double /*value*/) { return FALSE; }

int getVehicleParts(Vehicle /*vehicle*/, uint32_t* /*out*/, int /*cap*/) { return -1; }

BOOL addVehiclePart(Vehicle /*vehicle*/, uint32_t /*part*/) { return FALSE; }

BOOL removeVehiclePart(Vehicle /*vehicle*/, uint32_t /*part*/) { return FALSE; }

uint32_t getGameVersion() {
    const pengvin_host_api_t* h = pv::host();
    return h ? h->title_timestamp : 0u;
}

void* getGameImage(size_t* size) {
    const pengvin_host_api_t* h = pv::host();
    if (!h) {
        if (size)
            *size = 0;
        return nullptr;
    }
    if (size)
        *size = h->title_image_size;
    return reinterpret_cast<void*>(h->title_base);
}

void logLine(const char* utf8) { pv::log(utf8 ? utf8 : ""); }

BOOL memRead(const void* address, void* out, size_t size) {
    const pengvin_host_api_t* h = pv::host();
    if (!h || !h->memory.read || !address || !out)
        return FALSE;
    const PvUnguarded ung;
    return h->memory.read(reinterpret_cast<uintptr_t>(address), static_cast<uint8_t*>(out), size)
               ? TRUE
               : FALSE;
}

int hookInstall(HMODULE /*module*/, void* target, void* detour, void** original,
                const void* expected, int expectedSize) {
    return pv::hook_install(target, detour, original, expected, expectedSize);
}

BOOL hookRemove(int id) { return pv::hook_remove(id) ? TRUE : FALSE; }

void unloadHandlerRegister(HMODULE /*module*/, void (*handler)()) { pv::add_unload_handler(handler); }

}  // extern "C"

namespace pv {
// Unpins the tasks a fiber's spawn deferred, on the title's own script thread (the tick
// callback), where the real TEB is live and no fiber guard page sits below the stack the task
// machinery walks. Each holder is freed once its unpin is issued. Defined out here, past the
// ViceHook extern "C" block: this is a C++ pv:: function, matching its pv_shim.h declaration.
void drain_deferred_unpins() {
    std::vector<uint64_t*> due;
    {
        std::lock_guard<std::mutex> lock(g_unpin_lock);
        if (g_unpin_queue.empty())
            return;
        due.swap(g_unpin_queue);
    }
    const pengvin_host_api_t* h = pv::host();
    static std::atomic<uint32_t> drains{0};
    if (++drains <= 3)
        pv::logf("deferred unpin: %zu task(s) released on the tick thread", due.size());
    // Scope the script thread's home TEB bounds around the unpin — the title's stack-zeroing
    // walk needs bounds that match the stack it runs on — then PUT BACK whatever bounds were live
    // before. The old restore_tick_teb forced home and left it there, but the non-home bounds the
    // drain kept finding were the TITLE's own task-stack bounds (not the port's fiber stacks):
    // clobbering them made the title's walk fault when it returned to its task stack.
    {
        const pv::HomeTebScope home_teb;
        for (uint64_t* holder : due) {
            uint64_t unpin_rax = 0;
            uint32_t unpin_sig = 0;
            const uint64_t unpin_args[2] = {reinterpret_cast<uint64_t>(holder), 0};
            if (h && h->memory.call_win64)
                h->memory.call_win64(h->title_base + kTaskUnpinRva, unpin_args, 2, &unpin_rax,
                                     &unpin_sig);
            free(holder);
        }
    }
}
}  // namespace pv