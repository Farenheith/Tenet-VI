#include "main.h"

#include "tasks.h"

#include <cstdio>
#include <cstring>

namespace tasks {
namespace {

// Diagnostics: every stage of the task chain fails silently -- PV_TRY swallows the fault, a null
// pool or an unreadable component just returns false -- so "0 tasks kept" in the rewind summary
// cannot be traced to a stage. Each guarded stage records where it stopped; the first occurrence
// of each is logged. The checks themselves are untouched.
int g_readFail = 0;  // readGuarded: 1 ped object, 2 not a ped, 3 no component, 4 no root, 5 fault
int g_copyFail = 0;  // copyGuarded: 1 no pool, 2 pool over limit, 3 outside pool, 4 no clone, 5 pure-call, 6 fault
bool g_toldRead[6] = {};
bool g_toldCopy[7] = {};
bool g_toldGiveFault = false, g_toldFirstCopy = false, g_toldGiven = false;

void logReadFail() {
    const int s = g_readFail;
    if (s >= 1 && s <= 5 && !g_toldRead[s]) {
        g_toldRead[s] = true;
        logLine(s == 1 ? "tasks: a read found no ped object behind the entity"
              : s == 2 ? "tasks: a read target is not a ped (its type is not 3)"
              : s == 3 ? "tasks: a ped carries no task component"
              : s == 4 ? "tasks: a ped's task component has no root in any of the six slots"
                       : "tasks: reading a ped's task faulted; the guard took it");
    }
}
void logCopyFail() {
    const int s = g_copyFail;
    if (s >= 1 && s <= 6 && !g_toldCopy[s]) {
        g_toldCopy[s] = true;
        logLine(s == 1 ? "tasks: the task pool pointer is null"
              : s == 2 ? "tasks: the game's task pool is over the copy limit"
              : s == 3 ? "tasks: the task lies outside the pool the copier knows"
              : s == 4 ? "tasks: a task carries no clone function"
              : s == 5 ? "tasks: a task's clone is the pure-call stub"
                       : "tasks: copying a task faulted; the guard took it");
    }
}

// Build 1.0.2.1. The ped task component has five trees; the first, at +0xA80, is what the body does, one slot per priority.
// Vehicles have their own CVehicleIntelligence component (0x4FE39F0) with 4 task trees: T0 (+0x78) primary driving mission,
// T1 (+0x80) secondary, T2 (+0x88) tertiary, T3 (+0x90) temp-action / crash-brake / swerve overrides.
constexpr size_t kEntityOf = 0x4372D0, kTaskComp = 0x4DA10F0, kGiveTask = 0x1A5F680, kTaskPool = 0xAB56668;
constexpr size_t kVehIntelComp = 0x4FE39F0, kSetVehTask = 0x12129F0, kClearVehT0 = 0x56B8B70, kClearVehT3 = 0x3797B0, kResetVehCtrl = 0x56B8E60;
constexpr size_t kPureCall = 0x5F40510;
constexpr size_t kRoots = 0xA80, kRunning = 0x350, kRunningCount = 0x3B8;
constexpr int kSlots = 6;
constexpr uint32_t kScriptTask = 0xFC;  // what TASK_WANDER_STANDARD announces itself as
// The game stops dead when its pool of 2500 tasks runs out, so copies stay well clear of that.
constexpr int kMostHeld = 700;  // room for both peds and active vehicles on busy streets
constexpr uint32_t kPoolLimit = 1700;

// The title's functions are Win64. Under MSVC that is the default; GCC needs ms_abi spelled out
// (PV_WIN64) or the arguments land in the wrong registers, the call faults, and the guard swallows
// it -- the task chain then dies in silence. Only calls need marking; data reads do not.
typedef PV_WIN64 uint8_t* (*FnEntityOf)(const Entity*);
typedef PV_WIN64 uint8_t* (*FnCompGet)(uint32_t);  // kTaskComp / kVehIntelComp: id -> component
typedef PV_WIN64 void (*FnGiveTask)(const Entity*, void*, uint32_t, float, float, bool, bool, bool, bool);
typedef PV_WIN64 void (*FnVehVoid)(uint8_t*);        // kClearVehT3 / kResetVehCtrl
typedef PV_WIN64 void (*FnClearVehT0)(uint8_t*, bool);
typedef PV_WIN64 bool (*FnSetVehTask)(uint8_t*, void**);
typedef PV_WIN64 void* (*FnClone)(void*);            // a task's vtable[4]
typedef PV_WIN64 void (*FnDestroy)(void*, uint32_t);  // a task's vtable entry

int g_held = 0;
bool g_abandoned = false;

uint8_t* gameImage() {
    size_t size = 0;
    const uint32_t ver = getGameVersion();
    auto* g = ver == 1794606036 ? static_cast<uint8_t*>(getGameImage(&size)) : nullptr;
    if (!g) {
        logLine(ver == 1794606036 ? "tasks: the game image is not mapped; ped and vehicle tasks stay unread"
                                  : "tasks: the version gate saw a different build; ped and vehicle tasks stay unread");
        return nullptr;
    }
    const bool e = !memcmp(g + kEntityOf, "\x41\x57\x41\x56\x41\x54\x56\x57\x53\x48\x83\xec\x38", 13);
    const bool t = !memcmp(g + kTaskComp, "\x89\xc8\x25\x00\x00\x3e\x00\x3d\x00\x00\x06\x00", 12);
    const bool v = !memcmp(g + kGiveTask, "\x41\x57\x41\x56\x41\x55\x41\x54\x56\x57\x55\x53\x48\x83\xec\x78", 16);
    if (!e || !t || !v) {
        logLine(!e ? "tasks: the entity-resolver signature did not match this image"
              : !t ? "tasks: the task-component signature did not match this image"
                   : "tasks: the give-task signature did not match this image");
        return nullptr;
    }
    return g;
}

bool hasVehicleIntel(uint8_t* g) {
    return g && !memcmp(g + kVehIntelComp, "\x89\xc8\x25\x00\x00\x3e\x00\x3d\x00\x00\x04\x00\x75", 13) &&
           !memcmp(g + kSetVehTask, "\x56\x57\x53\x48\x83\xec\x30\x48\x83\x3a\x00\x48\x89", 13) &&
           !memcmp(g + kClearVehT0, "\x56\x57\x53\x48\x83\xec\x20\xf6\x41\x08\x01\x75\x16", 13) &&
           !memcmp(g + kClearVehT3, "\x56\x57\x48\x83\xec\x28\xf6\x41\x08\x01\x75\x2e\x48", 13) &&
           !memcmp(g + kResetVehCtrl, "\x56\x57\x48\x83\xec\x38\x48\x83\xe1\xf0\x8b\x89\x9c", 13);
}

uint8_t* game() {
    static uint8_t* g = gameImage();
    return g;
}

bool vehIntelReady() {
    static const bool ok = hasVehicleIntel(game());
    return ok;
}

uint32_t hashSubtasks(uint8_t* t, int depth) {
    if (!t || depth > 4) return 0;
    const uint32_t d0 = *reinterpret_cast<uint32_t*>(t + 0xD0);
    uint32_t h = (d0 & 0x7FFu) * 0x9E3779B1u;
    const int n = *reinterpret_cast<int*>(t + 0x68);
    if (n <= 0 || n > 8) return h;
    for (int i = 0; i < n; i++) {
        auto* sub = *reinterpret_cast<uint8_t**>(t + 0x20 + static_cast<size_t>(i) * 8);
        if (sub) h = h * 31u + hashSubtasks(sub, depth + 1);
    }
    return h;
}

bool readVehicleGuarded(uint8_t* g, const Entity* e, VehicleDoing* out) {
    PV_TRY {
        auto* veh = reinterpret_cast<FnEntityOf>(g + kEntityOf)(e);
        if (!veh || veh[0x30] != 2) return false;
        auto* comp = reinterpret_cast<FnCompGet>(g + kVehIntelComp)(*reinterpret_cast<uint32_t*>(veh + 0x9C));
        if (!comp || (comp[8] & 1)) return false;
        if (auto* tree0 = *reinterpret_cast<uint8_t**>(comp + 0x78)) {
            const int act = *reinterpret_cast<int*>(tree0 + 0x10);
            const int cnt = *reinterpret_cast<int*>(tree0 + 0x50);
            if (act >= 0 && act < cnt && cnt <= 12) {
                if (auto* t = *reinterpret_cast<uint8_t**>(tree0 + 0x20 + static_cast<size_t>(act) * 8)) {
                    out->primary.root = reinterpret_cast<uintptr_t>(t);
                    out->primary.serial = *reinterpret_cast<uint32_t*>(t + 8);
                    out->primary.type = static_cast<uint16_t>(*reinterpret_cast<uint32_t*>(t + 0xD0) & 0x7FFu);
                    out->primary.slot = static_cast<int8_t>(act);
                    out->primary.chain = hashSubtasks(t, 0);
                }
            }
        }
        if (auto* tree3 = *reinterpret_cast<uint8_t**>(comp + 0x90)) {
            const int act = *reinterpret_cast<int*>(tree3 + 0x10);
            const int cnt = *reinterpret_cast<int*>(tree3 + 0x50);
            if (act >= 0 && act < cnt && cnt <= 12) {
                if (auto* t3 = *reinterpret_cast<uint8_t**>(tree3 + 0x20 + static_cast<size_t>(act) * 8)) {
                    out->tempType = static_cast<uint16_t>(*reinterpret_cast<uint32_t*>(t3 + 0xD0) & 0x7FFu);
                    out->tempSerial = *reinterpret_cast<uint32_t*>(t3 + 8);
                }
            }
        }
        return true;
    } PV_EXCEPT (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool readGuarded(uint8_t* g, const Entity* e, Doing* out) {
    PV_TRY {
        auto* ped = reinterpret_cast<FnEntityOf>(g + kEntityOf)(e);
        if (!ped) { g_readFail = 1; return false; }
        if (ped[0x30] != 3) { g_readFail = 2; return false; }
        auto* comp = reinterpret_cast<FnCompGet>(g + kTaskComp)(*reinterpret_cast<uint32_t*>(ped + 0x9C));
        if (!comp) { g_readFail = 3; return false; }
        auto** roots = reinterpret_cast<uint8_t**>(comp + kRoots);
        for (int i = 0; i < kSlots; i++) {
            if (!roots[i]) continue;
            out->root = reinterpret_cast<uintptr_t>(roots[i]);
            out->serial = *reinterpret_cast<uint32_t*>(roots[i] + 8);
            out->type = static_cast<uint16_t>(*reinterpret_cast<uint32_t*>(roots[i] + 0xD0) & 0x7FF);
            out->slot = static_cast<int8_t>(i);
            break;
        }
        if (out->slot < 0) { g_readFail = 4; return false; }
        const int n = *reinterpret_cast<int*>(comp + kRunningCount);
        const auto* running = reinterpret_cast<uint32_t*>(comp + kRunning);
        for (int i = 0; i < n && i < 26; i++)
            if (!(running[i] >> 12 & 15) && static_cast<int>(running[i] >> 8 & 15) == out->slot) out->chain += (running[i] >> 16) * 0x9E3779B1u;
        return true;
    } PV_EXCEPT (EXCEPTION_EXECUTE_HANDLER) {
        g_readFail = 5;
        return false;
    }
}

struct Pool { uint8_t* items; uint32_t stride, capacity, used; };

void* copyGuarded(uint8_t* g, uint8_t* task) {
    PV_TRY {
        const auto* pool = *reinterpret_cast<Pool**>(g + kTaskPool);
        if (!pool) { g_copyFail = 1; return nullptr; }
        if (pool->used > kPoolLimit) { g_copyFail = 2; return nullptr; }
        if (task < pool->items || task >= pool->items + static_cast<size_t>(pool->stride) * pool->capacity) { g_copyFail = 3; return nullptr; }
        auto** vtable = *reinterpret_cast<void***>(task);
        if (!vtable || !vtable[4]) { g_copyFail = 4; return nullptr; }
        if (vtable[4] == g + kPureCall) { g_copyFail = 5; return nullptr; }
        return reinterpret_cast<FnClone>(vtable[4])(task);
    } PV_EXCEPT (EXCEPTION_EXECUTE_HANDLER) {
        g_copyFail = 6;
        return nullptr;
    }
}

void destroy(void* task) {
    PV_TRY {
        void** vt = *reinterpret_cast<void***>(task);      // task[0]
        FnDestroy fn = *reinterpret_cast<FnDestroy*>(vt);  // vt[0], called Win64
        fn(task, 1);
    } PV_EXCEPT (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool giveGuarded(uint8_t* g, const Entity* e, void* task) {
    PV_TRY {
        reinterpret_cast<FnGiveTask>(g + kGiveTask)(e, task, kScriptTask, 0, 0, false, false, false, false);
        return true;
    } PV_EXCEPT (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool clearVehT3Guarded(uint8_t* g, const Entity* e) {
    PV_TRY {
        auto* veh = reinterpret_cast<FnEntityOf>(g + kEntityOf)(e);
        if (!veh || veh[0x30] != 2) return false;
        auto* comp = reinterpret_cast<FnCompGet>(g + kVehIntelComp)(*reinterpret_cast<uint32_t*>(veh + 0x9C));
        if (!comp || (comp[8] & 1)) return false;
        reinterpret_cast<FnVehVoid>(g + kClearVehT3)(comp);
        return true;
    } PV_EXCEPT (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool clearVehT0Guarded(uint8_t* g, const Entity* e) {
    PV_TRY {
        auto* veh = reinterpret_cast<FnEntityOf>(g + kEntityOf)(e);
        if (!veh || veh[0x30] != 2) return false;
        auto* comp = reinterpret_cast<FnCompGet>(g + kVehIntelComp)(*reinterpret_cast<uint32_t*>(veh + 0x9C));
        if (!comp || (comp[8] & 1)) return false;
        reinterpret_cast<FnClearVehT0>(g + kClearVehT0)(comp, true);
        return true;
    } PV_EXCEPT (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void resetVehCtrlGuarded(uint8_t* g, const Entity* e) {
    PV_TRY {
        auto* veh = reinterpret_cast<FnEntityOf>(g + kEntityOf)(e);
        if (!veh || veh[0x30] != 2) return;
        reinterpret_cast<FnVehVoid>(g + kResetVehCtrl)(veh);
    } PV_EXCEPT (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool setVehTaskGuarded(uint8_t* g, const Entity* e, void* task) {
    PV_TRY {
        auto* veh = reinterpret_cast<FnEntityOf>(g + kEntityOf)(e);
        if (!veh || veh[0x30] != 2) {
            destroy(task);
            return false;
        }
        void* slot = task;
        return reinterpret_cast<FnSetVehTask>(g + kSetVehTask)(veh, &slot);
    } PV_EXCEPT (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}  // namespace

bool same(const Doing& a, const Doing& b) { return a.slot == b.slot && a.root == b.root && a.serial == b.serial && a.type == b.type; }

Doing read(const Entity& e, const Doing* before, bool wantCopy) {
    Doing d;
    uint8_t* g = game();
    if (!g) return {};  // game() logged why it refused
    if (!readGuarded(g, &e, &d)) {
        logReadFail();
        return {};
    }
    if (before && same(*before, d)) d.copy = before->copy;
    if (!d.copy && wantCopy && g_held < kMostHeld) {
        if (void* task = copyGuarded(g, reinterpret_cast<uint8_t*>(d.root))) {
            g_held++;
            d.copy = std::shared_ptr<void>(task, [](void* t) { if (!g_abandoned) destroy(t), g_held--; });
            if (!g_toldFirstCopy) {
                g_toldFirstCopy = true;
                char line[112];
                snprintf(line, sizeof(line), "tasks: the first task copy was taken (slot %d, type %04x, %d held)", d.slot, d.type, g_held);
                logLine(line);
            }
        } else {
            logCopyFail();
        }
    }
    return d;
}

bool give(const Entity& e, const Doing& then) {
    uint8_t* g = game();
    if (!g || !then.copy) return false;
    void* task = copyGuarded(g, static_cast<uint8_t*>(then.copy.get()));
    if (!task) {
        logCopyFail();  // the stage line says why the clone failed
        return false;
    }
    if (!giveGuarded(g, &e, task)) {
        if (!g_toldGiveFault) {
            g_toldGiveFault = true;
            logLine("tasks: giving a task back faulted; the guard took it");
        }
        return false;
    }
    if (!g_toldGiven) {
        g_toldGiven = true;
        char line[112];
        snprintf(line, sizeof(line), "tasks: the first held task was given back (slot %d, type %04x)", then.slot, then.type);
        logLine(line);
    }
    return true;
}

VehicleDoing readVehicle(const Entity& e, const VehicleDoing* before, bool wantCopy) {
    VehicleDoing vd;
    if (!vehIntelReady() || !readVehicleGuarded(game(), &e, &vd)) return {};
    if (vd.primary.root) {
        if (before && same(before->primary, vd.primary)) vd.primary.copy = before->primary.copy;
        if (!vd.primary.copy && wantCopy && g_held < kMostHeld) {
            if (void* task = copyGuarded(game(), reinterpret_cast<uint8_t*>(vd.primary.root))) {
                g_held++;
                vd.primary.copy = std::shared_ptr<void>(task, [](void* t) { if (!g_abandoned) destroy(t), g_held--; });
            }
        }
    }
    return vd;
}

bool restoreVehicle(const Entity& e, const VehicleDoing& then, bool forceFresh) {
    if (!vehIntelReady()) return false;
    VehicleDoing now_;
    if (!readVehicleGuarded(game(), &e, &now_)) return false;
    bool changed = false;
    if (now_.tempType != 0 && (then.tempType == 0 || now_.tempType != then.tempType || now_.tempSerial != then.tempSerial))
        changed |= clearVehT3Guarded(game(), &e);
    const bool primaryDiff = !same(now_.primary, then.primary) || now_.primary.chain != then.primary.chain;
    if (then.primary.copy) {
        if (primaryDiff || changed || forceFresh) {
            if (void* task = copyGuarded(game(), static_cast<uint8_t*>(then.primary.copy.get())))
                changed |= setVehTaskGuarded(game(), &e, task);
        }
    } else if (then.primary.slot < 0 && now_.primary.slot >= 0) {
        changed |= clearVehT0Guarded(game(), &e);
    }
    if (changed) resetVehCtrlGuarded(game(), &e);
    return changed;
}

int held() { return g_held; }
void abandon() { g_abandoned = true; }

}  // namespace tasks
