// Rewinds game stats (including Criminal Profile / Psychopath / Professional / Hardened / Irredeemable progression,
// kill counters, Relationship value and Police Heat) when rewinding past the last 15 seconds.
#pragma once
#include <windows.h>

#include <cstdint>

namespace stats {

struct StatId {
    uint32_t a = 0, b = 0, c = 0;
};

bool install(HMODULE module);
void clock(double now);
void recordWorld(double now);
void clear();
// Undoes all stat writes, progression-table mutations, relationship shifts and newly gained police heat after CURSOR.
// Returns total number of stat/progression changes reversed.
int rewindTo(double cursor);

}  // namespace stats
