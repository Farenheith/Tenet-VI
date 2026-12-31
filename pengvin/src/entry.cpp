// SPDX-License-Identifier: GPL-3.0-or-later
// The mod entry: what Windows' DllMain(DLL_PROCESS_ATTACH) did for a ViceHook plugin, done
// here. PengVIn calls pengvin_mod_entry once when the title starts; the plugin's own attach
// (plugin.cpp's DllMain) runs from it, unchanged, with a sentinel module handle.
//
// The callbacks pump the fiber scheduler, render the draw queue on the overlay, fire the
// keyboard handler and consume the held pad buttons; shutdown runs the plugin's unload
// handler and detaches it.
#include "pv_shim.h"

extern BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved);

namespace {

// The module handle Tenet-VI passes around (to scriptRegister, holdGamePad, the installs).
// On Linux it is only an identity, so a sentinel in this library stands in for the .asi.
int g_module_sentinel = 0;
const HMODULE kModule = reinterpret_cast<HMODULE>(&g_module_sentinel);

void tick_cb(uintptr_t /*user*/, uint32_t /*frame*/, double /*dt*/, bool /*player_ready*/) {
    // Once, before any fiber runs: remember the script thread's real TEB stack bounds, so the
    // tick can put them back before it calls into the title (a yielded fiber leaves them dirty).
    pv::capture_tick_teb();
    try {
        pv::pump_fibers();
    } catch (...) {
        pv::log("the fiber pump threw; scripts stopped");
    }
    // The title's own script thread, real TEB live: the safe place to unpin the tasks the
    // fibers deferred (a fiber's guard page sits below the stack the task machinery walks).
    pv::drain_deferred_unpins();
    pv::swap_draw_queue();
}

void overlay_cb(uintptr_t /*user*/, const pengvin_overlay_t* surface) {
    try {
        pv::render_draw_queue(surface);
    } catch (...) {
    }
}

bool key_cb(uintptr_t /*user*/, uint8_t vk, bool down, uint16_t repeats, uint8_t modifiers) {
    try {
        return pv::key_event(vk, down, repeats, modifiers);
    } catch (...) {
        return false;
    }
}

uint32_t gamepad_cb(uintptr_t /*user*/, uint32_t slot, bool connected, pengvin_pad_t* pad) {
    try {
        return pv::gamepad_event(slot, connected, pad);
    } catch (...) {
        return 0;
    }
}

void shutdown_cb(uintptr_t /*user*/) {
    // The plugin's unload handler ends a rewind gracefully; then its detach runs, and the
    // fibers stop. Never throws across the callback boundary.
    try {
        pv::run_unload_handlers();
    } catch (...) {
        pv::log("the unload handlers threw");
    }
    try {
        pv::cancel_all_fibers();
        DllMain(kModule, DLL_PROCESS_DETACH, nullptr);
    } catch (...) {
        pv::log("the plugin's detach threw");
    }
}

}  // namespace

extern "C" __attribute__((visibility("default"))) bool pengvin_mod_entry(
    const pengvin_host_api_t* host, pengvin_mod_callbacks_t* callbacks) {
    if (!host || !callbacks)
        return false;
    if (host->abi_version != PENGVIN_MOD_ABI_VERSION)
        return false;
    // The shared detour chain (hooks) and the fibers/draw2d queue need ABI v1.6; anything
    // older is told to update through mod.toml's abi before the host even gets here.
    if (host->size < offsetof(pengvin_host_api_t, detours) + sizeof(host->detours))
        return false;

    pv::shim_init(host, callbacks);
    pv::logf("Tenet-VI PengVIn port loading; title timestamp %u (the RVA features gate on "
             "1794606036)",
             host->title_timestamp);
    if (host->title_timestamp != 1794606036)
        pv::log("warning: a title build other than 1.0.2.1; the hooked features self-disable");

    // Before any guarded code runs: the plugin's attach already reads title memory.
    pv_install_fault_guard();

    callbacks->user = 0;
    callbacks->tick = tick_cb;
    if (!callbacks->overlay)
        callbacks->overlay = overlay_cb;
    callbacks->on_key = key_cb;
    callbacks->on_gamepad = gamepad_cb;
    callbacks->shutdown = shutdown_cb;

    // The plugin's own attach: registers the scripts, the keyboard handler and the unload
    // handler, exactly as DllMain(DLL_PROCESS_ATTACH) did on Windows.
    const BOOL attached = DllMain(kModule, DLL_PROCESS_ATTACH, nullptr);
    if (!attached) {
        pv::log("the plugin's attach refused to load");
        return false;
    }
    pv::log("loaded: hold LB + RB (or Page Down) to rewind");
    return true;
}