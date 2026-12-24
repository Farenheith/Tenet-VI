#include "main.h"

#include "tasks.h"

#include <cstring>

namespace tasks {
namespace {

// Build 1.0.2.1. The task component has five trees; the first, at +0xA80, is what the body does, one slot for each priority.
constexpr size_t kEntityOf = 0x4372D0, kTaskComp = 0x4DA10F0, kGiveTask = 0x1A5F680, kTaskPool = 0xAB56668;
constexpr size_t kRoots = 0xA80, kRunning = 0x350, kRunningCount = 0x3B8;
constexpr int kSlots = 6;
constexpr uint32_t kScriptTask = 0xFC;  // what TASK_WANDER_STANDARD announces itself as
// The game stops dead when its pool of 2500 tasks runs out, so copies stay well clear of that.
constexpr int kMostHeld = 400;
constexpr uint32_t kPoolLimit = 1700;

int g_held = 0;
bool g_abandoned = false;

uint8_t* gameImage() {
    size_t size = 0;
    auto* g = getGameVersion() == 1794606036 ? static_cast<uint8_t*>(getGameImage(&size)) : nullptr;
    return g && !memcmp(g + kEntityOf, "\x41\x57\x41\x56\x41\x54\x56\x57\x53\x48\x83\xec\x38", 13) &&
                   !memcmp(g + kTaskComp, "\x89\xc8\x25\x00\x00\x3e\x00\x3d\x00\x00\x06\x00", 12) &&
                   !memcmp(g + kGiveTask, "\x41\x57\x41\x56\x41\x55\x41\x54\x56\x57\x55\x53\x48\x83\xec\x78", 16)
               ? g
               : nullptr;
}

uint8_t* game() {
    static uint8_t* g = gameImage();
    return g;
}

bool readGuarded(uint8_t* g, const Entity* e, Doing* out) {
    __try {
        auto* ped = reinterpret_cast<uint8_t* (*)(const Entity*)>(g + kEntityOf)(e);
        if (!ped || ped[0x30] != 3) return false;
        auto* comp = reinterpret_cast<uint8_t* (*)(uint32_t)>(g + kTaskComp)(*reinterpret_cast<uint32_t*>(ped + 0x9C));
        if (!comp) return false;
        auto** roots = reinterpret_cast<uint8_t**>(comp + kRoots);
        for (int i = 0; i < kSlots; i++) {
            if (!roots[i]) continue;
            out->root = reinterpret_cast<uintptr_t>(roots[i]);
            out->serial = *reinterpret_cast<uint32_t*>(roots[i] + 8);
            out->type = static_cast<uint16_t>(*reinterpret_cast<uint32_t*>(roots[i] + 0xD0) & 0x7FF);
            out->slot = static_cast<int8_t>(i);
            break;
        }
        if (out->slot < 0) return false;
        const int n = *reinterpret_cast<int*>(comp + kRunningCount);
        const auto* running = reinterpret_cast<uint32_t*>(comp + kRunning);
        for (int i = 0; i < n && i < 26; i++)
            if (!(running[i] >> 12 & 15) && static_cast<int>(running[i] >> 8 & 15) == out->slot) out->chain += (running[i] >> 16) * 0x9E3779B1u;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct Pool { uint8_t* items; uint32_t stride, capacity, used; };

void* copyGuarded(uint8_t* g, uint8_t* task) {
    __try {
        const auto* pool = *reinterpret_cast<Pool**>(g + kTaskPool);
        if (!pool || pool->used > kPoolLimit || task < pool->items || task >= pool->items + static_cast<size_t>(pool->stride) * pool->capacity) return nullptr;
        return reinterpret_cast<void* (***)(void*)>(task)[0][4](task);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void destroy(void* task) {
    __try {
        reinterpret_cast<void (***)(void*, uint32_t)>(task)[0][0](task, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool giveGuarded(uint8_t* g, const Entity* e, void* task) {
    __try {
        reinterpret_cast<void (*)(const Entity*, void*, uint32_t, float, float, bool, bool, bool, bool)>(g + kGiveTask)(e, task, kScriptTask, 0, 0, false, false, false, false);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}  // namespace

bool same(const Doing& a, const Doing& b) { return a.slot == b.slot && a.root == b.root && a.serial == b.serial && a.type == b.type; }

Doing read(const Entity& e, const Doing* before, bool wantCopy) {
    Doing d;
    if (!game() || !readGuarded(game(), &e, &d)) return {};
    if (before && same(*before, d)) d.copy = before->copy;
    if (!d.copy && wantCopy && g_held < kMostHeld) {
        if (void* task = copyGuarded(game(), reinterpret_cast<uint8_t*>(d.root))) {
            g_held++;
            d.copy = std::shared_ptr<void>(task, [](void* t) { if (!g_abandoned) destroy(t), g_held--; });
        }
    }
    return d;
}

bool give(const Entity& e, const Doing& then) {
    if (!game() || !then.copy) return false;
    void* task = copyGuarded(game(), static_cast<uint8_t*>(then.copy.get()));
    return task && giveGuarded(game(), &e, task);
}

int held() { return g_held; }
void abandon() { g_abandoned = true; }

}  // namespace tasks
