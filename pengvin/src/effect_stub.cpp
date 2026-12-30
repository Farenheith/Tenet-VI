// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 1 of the port ships the rewind without its visual effect; phase 3 rebuilds it over
// the host's pre-upscale hook (world api, ABI 1.6): the frame it hands over carries the
// VkDevice, a command buffer, the game's colour, depth and motion images and the output —
// the Vulkan-side equivalent of what the upstream effect.cpp does through the title's D3D12
// queues. The hook has no SDK documentation, so step one is a probe: register it, log what
// a frame carries, and let the first game sessions answer the contract's questions (is it
// called every frame, in which layouts, from which thread) before any Vulkan is recorded.
//
// Until then the stub keeps every call site whole: no copies are made, nothing is drawn,
// kind() answers None, and the rewind's own on-screen counter and progress bar
// (plugin.cpp's drawOverlay) still show.
#include "natives.h"
#include "effect.h"
#include "pv_shim.h"

#include <atomic>

namespace effect {
namespace {

std::atomic<uint64_t> g_probe_calls{0};
uint64_t g_probe_handle = 0;

void probe_frame(uintptr_t /*user*/, const pengvin_pre_upscale_frame_t* f) {
    const uint64_t n = ++g_probe_calls;
    if (n > 3 && n % 600 != 0)
        return;  // the first few calls, then about one log per ten seconds
    pv::logf("pre_upscale probe #%llu: size=%u device=%p physical=%p cmd=%p color=%llu %ux%u "
             "depth=%llu motion=%llu output=%llu proc=%s",
             static_cast<unsigned long long>(n), f->size,
             reinterpret_cast<void*>(f->device), reinterpret_cast<void*>(f->physical_device),
             reinterpret_cast<void*>(f->cmd),
             static_cast<unsigned long long>(f->color_image), f->color_width, f->color_height,
             static_cast<unsigned long long>(f->depth_image),
             static_cast<unsigned long long>(f->motion_image),
             static_cast<unsigned long long>(f->output_image),
             f->get_device_proc_addr ? "yes" : "no");
}

}  // namespace

Settings parse(const std::string& /*text*/) {
    Settings s;
    s.kind = Kind::None;
    return s;
}

void install(HMODULE /*module*/) {
    const pengvin_host_api_t* h = pv::host();
    if (h && h->world.register_pre_upscale) {
        g_probe_handle = h->world.register_pre_upscale(h->world.ctx, &probe_frame, 0);
        if (g_probe_handle)
            pv::logf("pre_upscale probe registered (handle %llu); phase 3 will draw the effect "
                     "through it",
                     static_cast<unsigned long long>(g_probe_handle));
        else
            pv::log("pre_upscale probe: the host refused the registration");
    } else {
        pv::log("pre_upscale probe: this host has no pre-upscale hook");
    }
}

void uninstall() {
    const pengvin_host_api_t* h = pv::host();
    if (h && h->world.unregister_pre_upscale && g_probe_handle)
        h->world.unregister_pre_upscale(h->world.ctx, g_probe_handle);
    g_probe_handle = 0;
}

void makeCopies() {}  // the fiber ends at once: this port makes no copies

void begin() {}

void end() {}

Kind kind() { return Kind::None; }

bool owns(const Entity& /*e*/) { return false; }

void seeFrom(const Vector3& /*pos*/, const Vector3& /*rot*/, float /*fov*/) {}

void frame(Ped /*player*/, const State* /*then*/, const State* /*car*/, double /*dt*/) {}

}  // namespace effect