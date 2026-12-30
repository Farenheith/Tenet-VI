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

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <math.h>
#include <mutex>
#include <set>
#include <vector>

static float to_unit(float v) { return v < -1.f ? -1.f : v > 1.f ? 1.f : v; }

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
std::atomic<bool> g_spawn_warned {false};
std::atomic<bool> g_field_warned {false};
}  // namespace

int worldGetAll(int /*kind*/, Entity* /*out*/, int /*cap*/) {
    if (!g_world_warned.exchange(true))
        pv::log("worldGetAll is not available on the PengVIn port; the plugin's own pool "
                "reader is the path in use");
    return -1;
}

BOOL poolCapacity(int /*kind*/, int* /*used*/, int* /*max*/) { return FALSE; }

BOOL spawnObject(uint64_t /*modelKey*/, Vector3 /*pos*/, Object* /*out*/) {
    if (!g_spawn_warned.exchange(true))
        pv::log("spawning is not available on the PengVIn port yet; reborn cars, peds and "
                "ghosts are left out");
    return FALSE;
}

BOOL spawnVehicle(uint64_t /*modelKey*/, Vector3 /*pos*/, float /*heading*/, Vehicle* /*out*/) {
    if (!g_spawn_warned.exchange(true))
        pv::log("spawning is not available on the PengVIn port yet; reborn cars, peds and "
                "ghosts are left out");
    return FALSE;
}

BOOL spawnPed(uint64_t /*modelKey*/, Vector3 /*pos*/, float /*heading*/, Ped* /*out*/) {
    if (!g_spawn_warned.exchange(true))
        pv::log("spawning is not available on the PengVIn port yet; reborn cars, peds and "
                "ghosts are left out");
    return FALSE;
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