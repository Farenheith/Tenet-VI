// Offline unit test for stats.cpp (stat write journal + reverse replay + relationship/heat rollback).
#include "main.h"

#include "stats.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define CHECK(x) ((x) ? void() : (printf("FAILED line %d: %s\n", __LINE__, #x), exit(1)))

static uint8_t* g_img;
static int32_t g_statInt = 10;
static float g_statFloat = 1.5f;
static double g_rel = 90.0, g_heat = 0.0;

using WriteIntFn = void (*)(const stats::StatId*, const int32_t*, const uint64_t*);
using WriteFloatFn = void (*)(const stats::StatId*, const float*, const uint64_t*);
static WriteIntFn g_detSetInt, g_detIncInt;
static WriteFloatFn g_detSetFloat, g_detIncFloat;

static void origSetInt(const stats::StatId*, const int32_t* v, const uint64_t*) { g_statInt = *v; }
static void origIncInt(const stats::StatId*, const int32_t* d, const uint64_t*) { g_statInt += *d; }
static void origSetFloat(const stats::StatId*, const float* v, const uint64_t*) { g_statFloat = *v; }
static void origIncFloat(const stats::StatId*, const float* d, const uint64_t*) { g_statFloat += *d; }
static int32_t readInt(const stats::StatId*) { return g_statInt; }
static float readFloat(const stats::StatId*) { return g_statFloat; }

extern "C" uint32_t getGameVersion() { return 1794606036; }
extern "C" void* getGameImage(size_t* size) { *size = 0xB000000; return g_img; }
extern "C" BOOL gameFieldGet(Entity, const char* name, double* value) {
    if (!strcmp(name, "relationship.value")) { *value = g_rel; return TRUE; }
    if (!strcmp(name, "police.heat_tier")) { *value = g_heat; return TRUE; }
    return FALSE;
}
extern "C" BOOL gameFieldSet(Entity, const char* name, double value) {
    if (!strcmp(name, "relationship.value")) { g_rel = value; return TRUE; }
    if (!strcmp(name, "police.heat_tier")) { g_heat = value; return TRUE; }
    return FALSE;
}
extern "C" int hookInstall(HMODULE, void* target, void* detour, void** original, const void*, int) {
    const size_t rva = static_cast<uint8_t*>(target) - g_img;
    if (rva == 0x330CC10) { g_detSetInt = reinterpret_cast<WriteIntFn>(detour); *original = reinterpret_cast<void*>(&origSetInt); return 1; }
    if (rva == 0x330C9C0) { g_detIncInt = reinterpret_cast<WriteIntFn>(detour); *original = reinterpret_cast<void*>(&origIncInt); return 2; }
    if (rva == 0x330CD20) { g_detSetFloat = reinterpret_cast<WriteFloatFn>(detour); *original = reinterpret_cast<void*>(&origSetFloat); return 3; }
    if (rva == 0x330CAE0) { g_detIncFloat = reinterpret_cast<WriteFloatFn>(detour); *original = reinterpret_cast<void*>(&origIncFloat); return 4; }
    CHECK(false);
    return 0;
}

static void putJump(size_t rva, void* fn) {
    uint8_t jump[] = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0};
    memcpy(jump + 2, &fn, 8);
    memcpy(g_img + rva, jump, sizeof(jump));
}

int main() {
    g_img = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0xB000000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    memcpy(g_img + 0xCA3610, "\x56\x48\x83\xec\x20", 5);
    memcpy(g_img + 0xAFF980, "\x56\x48\x83\xec\x20", 5);
    CHECK(stats::install(nullptr));
    putJump(0xCA3610, reinterpret_cast<void*>(&readInt));
    putJump(0xAFF980, reinterpret_cast<void*>(&readFloat));

    const stats::StatId id{1, 2, 3};
    const uint64_t fl = 1;
    stats::clock(1.0);
    stats::recordWorld(1.0);
    // At t = 2.0: player goes on a rampage (criminal profile int/float shift, relationship drops, police heat rises).
    stats::clock(2.0);
    const int32_t inc = 5;
    g_detIncInt(&id, &inc, &fl);
    CHECK(g_statInt == 15);
    const int32_t psycho = 99;
    g_detSetInt(&id, &psycho, &fl);
    CHECK(g_statInt == 99);
    const float fInc = 2.5f;
    g_detIncFloat(&id, &fInc, &fl);
    CHECK(std::fabs(g_statFloat - 4.0f) < 0.001f);
    g_rel = 72.0;
    g_heat = 2.0;
    stats::recordWorld(2.0);

    // Rewind to t = 1.5: everything from t = 2.0 must revert cleanly!
    const int undone = stats::rewindTo(1.5);
    CHECK(undone == 5);
    CHECK(g_statInt == 10);
    CHECK(std::fabs(g_statFloat - 1.5f) < 0.001f);
    CHECK(std::fabs(g_rel - 90.0) < 0.01);
    CHECK(g_heat < 0.5);

    puts("stats: ok");
    return 0;
}
