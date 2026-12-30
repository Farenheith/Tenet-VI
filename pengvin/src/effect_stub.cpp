// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 1 of the port ships the rewind without its visual effect: effect.cpp draws the
// sandevistan trail through the title's D3D12 command queues, which PengVIn translates to
// Vulkan and a mod cannot reach (the SDK audit says as much: "The title's swap chain is out
// of reach"). The rewind itself never depends on it -- effect.h: "Nothing here touches the
// rewind itself" -- and the plugin already treats Kind::None as a valid choice, so this
// stub keeps every call site whole: no copies are made, nothing is drawn, kind() answers
// None, and the rewind's own on-screen counter and progress bar (plugin.cpp's drawOverlay)
// still show.
//
// Phase 3 would rebuild the effect over the host's overlay or present API.
#include "natives.h"
#include "effect.h"

namespace effect {

Settings parse(const std::string& /*text*/) {
    Settings s;
    s.kind = Kind::None;
    return s;
}

void install(HMODULE /*module*/) {}

void uninstall() {}

void makeCopies() {}  // the fiber ends at once: this port makes no copies

void begin() {}

void end() {}

Kind kind() { return Kind::None; }

bool owns(const Entity& /*e*/) { return false; }

void seeFrom(const Vector3& /*pos*/, const Vector3& /*rot*/, float /*fov*/) {}

void frame(Ped /*player*/, const State* /*then*/, const State* /*car*/, double /*dt*/) {}

}  // namespace effect