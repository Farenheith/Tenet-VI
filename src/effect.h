// What a rewind looks like: "sandevistan" (a trail of coloured copies of the player in a tinted world), "basique" (the
// blue tape look) or "aucun". Read from Rewind-effet.txt beside the plugin at each rewind. Nothing here touches the rewind itself.
#pragma once
#include "timeline.h"

#include <string>

namespace effect {

enum class Kind { None, Basic, Sandevistan };
struct Settings {
    Kind kind = Kind::Sandevistan;
    uint32_t world = 0x00FF60, from = 0x2090FF, middle = 0x20E0E0, to = 0x40FF80;  // RRGGBB; the copies' from the nearest to the farthest
    float worldStrength = 0.75f, spacing = 0.45f, life = 1.6f, late = -0.5f;  // 0 to 1, metres, seconds, frames (<0 predicts player)
    int copies = 8;
    bool rainbow = false;
};
constexpr int kMostCopies = 16;
Settings parse(const std::string& text);

void install(HMODULE module);
void uninstall();
void makeCopies();  // a script of its own: makes the copies, never returns
void begin();  // a rewind starts
void end();    // and ends: the trail fades by itself
Kind kind();
bool owns(const Entity& e);  // one of the copies: never recorded
// Every frame, before poses::show(). THEN: the player as shown by the rewind, null when none runs.
void frame(Ped player, const State* then, double dt);

}  // namespace effect
