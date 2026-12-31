// SPDX-License-Identifier: GPL-3.0-or-later
// Internal surface shared between the port's translation units: entry, VH shim, fiber
// scheduler, draw queue, input state, hooks and the fault guard.
#pragma once

#include <pengvin_mod.h>

#include "main.h"
#include "windows.h"

namespace pv {

// ---- lifecycle ---------------------------------------------------------------------------------

void shim_init(const pengvin_host_api_t* host, pengvin_mod_callbacks_t* callbacks);
const pengvin_host_api_t* host();
void log(const char* line);
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// ---- fibers ------------------------------------------------------------------------------------

// Starts entry as a fiber on the title's script thread (the pump runs from the tick callback).
// Returns a handle, 0 when refused.
uint64_t spawn_fiber(HMODULE module, void (*entry)());
void cancel_fibers(HMODULE module);
void cancel_all_fibers();
// Runs every fiber that is due. Called from the tick callback (the script thread).
void pump_fibers();
// Unpins the tasks a spawn deferred to the tick (real TEB), off the fiber's guard page.
// Called from the tick callback, right after pump_fibers.
void drain_deferred_unpins();
// From inside a fiber: give the frame back, resuming after at least ms milliseconds.
void fiber_wait(uint32_t ms);
// The stack bounds of the fiber the pump is inside right now, 0 outside one.
void fiber_stack(uintptr_t* low, uintptr_t* high);
// The tick runs on the title's script thread, but the port's fibers are pumped from that same
// thread and a fiber that yields inside its PvTebScope suspends with the thread TEB still on the
// FIBER's stack. Capture the script thread's real bounds once at tick entry (before any fiber can
// dirty them) and restore them before the tick calls into the title, so the title's stack walk
// reads bounds that match the stack it is actually running on.
void capture_tick_teb();
void restore_tick_teb();
// Diagnostic: the live TEB's StackLimit (gs:0x10) right now — what a title __chkstk probes.
uintptr_t teb_stack_limit_now();
// Runs a block of title calls (the deferred unpin) on the script thread's home TEB bounds and
// then PUTS BACK whatever bounds were live before. The old restore_tick_teb forced home and
// left it there — but the non-home bounds the drain kept finding were NOT the port's fiber
// stacks (those are published and restored per turn); they were bounds the TITLE itself had set
// in the TEB for its own task stack. Clobbering them with home made the title's own __chkstk
// walk, back on its task stack, probe into a guard page. Scoping home to just the unpin and
// restoring after keeps the unpin safe and leaves the title's bounds intact for its continuations.
class HomeTebScope {
public:
    HomeTebScope();
    ~HomeTebScope();
    HomeTebScope(const HomeTebScope&) = delete;
    HomeTebScope& operator=(const HomeTebScope&) = delete;

private:
    bool m_active = false;
    uintptr_t m_teb = 0;
    uintptr_t m_prev_base = 0, m_prev_limit = 0;
};

// ---- draw queue (normalized 0..1, rendered on the overlay) ----------------------------------------

void draw_rect(float x, float y, float w, float h, uint32_t rgba);
void draw_line(float x1, float y1, float x2, float y2, float width, uint32_t rgba);
void draw_text(const char* utf8, float x, float y, float size, uint32_t rgba, int align);
// Tick: move the frame's queued draws to the shown set. Overlay: render the shown set.
void swap_draw_queue();
void render_draw_queue(const pengvin_overlay_t* surface);

// ---- input -----------------------------------------------------------------------------------------

// From the on_key callback: fire the registered KeyboardHandler(s) with the edge it implies.
bool key_event(uint8_t vk, bool down, uint16_t repeats, uint8_t modifiers);
// From the on_gamepad callback: the buttons of the current hold mask to consume, 0 for none.
uint32_t gamepad_event(uint32_t slot, bool connected, pengvin_pad_t* pad);
void set_hold_mask(uint32_t tenet_mask);
void note_padmask_limit();
void set_key_handler(KeyboardHandler handler);
void clear_key_handler(KeyboardHandler handler);

// ---- natives ------------------------------------------------------------------------------------------

void native_begin(uint64_t hash);
void native_push(uint64_t cell);
uint64_t* native_call();

// ---- hooks ---------------------------------------------------------------------------------------------

int hook_install(void* target, void* detour, void** original, const void* expected,
                 int expected_size);
bool hook_remove(int id);

// ---- unload handlers ------------------------------------------------------------------------------------

void add_unload_handler(void (*handler)());
void run_unload_handlers();

}  // namespace pv