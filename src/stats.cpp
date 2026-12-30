#include "main.h"

#include "stats.h"
#include "timeline.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>

namespace stats {
namespace {

// Build 1.0.2.1 stat store write hooks (from STAT_ID_SET_INT / _FLOAT / _INCREMENT_INT / _FLOAT vtable 0x63F1F80)
// and value readers (0xCA3610 GetInt, 0xAFF980 GetFloat), plus progression/relationship manager global 0xA94B7A8.
constexpr size_t kSetInt = 0x330CC10, kIncInt = 0x330C9C0, kSetFloat = 0x330CD20, kIncFloat = 0x330CAE0;
constexpr size_t kGetInt = 0xCA3610, kGetFloat = 0xAFF980;
constexpr size_t kProgressionGlobal = 0xA94B7A8;
constexpr char kStatPrologue[] = "\x41\x56\x56\x57\x53\x48\x83\xec\x28\x49\x89\xc9";

enum class Op : uint8_t { SetInt, IncInt, SetFloat, IncFloat };

struct Entry {
    double t = 0;
    Op op = Op::SetInt;
    StatId id{};
    int32_t iVal = 0;   // old value for SetInt, delta for IncInt
    float fVal = 0;     // old value for SetFloat, delta for IncFloat
    uint64_t flags = 1;
};

// Snapshot of the progression object's behavior-score tables (0xA94B7A8 -> +0x140 -> +0x30 / +0x40 / +0x50)
// plus relationship.value and police.heat_tier via ViceHook gameFieldGet/Set.
struct ScoreSlot {
    int32_t* addr = nullptr;
    int32_t val = 0;
};
struct WorldSnap {
    double t = 0;
    bool hasRel = false;
    double relValue = 0;
    bool hasHeat = false;
    double heatTier = 0;
    std::vector<ScoreSlot> scores;
};

using WriteIntFn = PV_WIN64 void (*)(const StatId*, const int32_t*, const uint64_t*);
using WriteFloatFn = PV_WIN64 void (*)(const StatId*, const float*, const uint64_t*);
using ReadIntFn = PV_WIN64 int32_t (*)(const StatId*);
using ReadFloatFn = PV_WIN64 float (*)(const StatId*);

uint8_t* g_game = nullptr;
WriteIntFn g_setInt = nullptr, g_incInt = nullptr;
WriteFloatFn g_setFloat = nullptr, g_incFloat = nullptr;
bool g_hasGetInt = false, g_hasGetFloat = false;
std::mutex g_lock;
std::deque<Entry> g_log;
std::deque<WorldSnap> g_world;
std::atomic<double> g_now{0};
std::atomic<bool> g_replaying{false};

bool readOldInt(const StatId* id, int32_t* out) {
    if (!g_game || !g_hasGetInt || !id) return false;
    PV_TRY {
        *out = reinterpret_cast<ReadIntFn>(g_game + kGetInt)(id);
        return true;
    } PV_EXCEPT (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool readOldFloat(const StatId* id, float* out) {
    if (!g_game || !g_hasGetFloat || !id) return false;
    PV_TRY {
        *out = reinterpret_cast<ReadFloatFn>(g_game + kGetFloat)(id);
        return std::isfinite(*out);
    } PV_EXCEPT (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void pushEntry(const Entry& e) {
    std::lock_guard<std::mutex> lock(g_lock);
    g_log.push_back(e);
    const double cutoff = e.t - kHistorySeconds - 1.0;
    while (g_log.size() > 4096 || (!g_log.empty() && g_log.front().t < cutoff)) g_log.pop_front();
}

PV_WIN64 void onSetInt(const StatId* id, const int32_t* val, const uint64_t* flags) {
    if (!g_replaying.load(std::memory_order_acquire) && id && val) {
        int32_t oldVal = 0;
        if (readOldInt(id, &oldVal) && oldVal != *val)
            pushEntry({g_now.load(std::memory_order_relaxed), Op::SetInt, *id, oldVal, 0.0f, flags ? *flags : 1ull});
    }
    g_setInt(id, val, flags);
}

PV_WIN64 void onIncInt(const StatId* id, const int32_t* delta, const uint64_t* flags) {
    if (!g_replaying.load(std::memory_order_acquire) && id && delta && *delta != 0)
        pushEntry({g_now.load(std::memory_order_relaxed), Op::IncInt, *id, *delta, 0.0f, flags ? *flags : 1ull});
    g_incInt(id, delta, flags);
}

PV_WIN64 void onSetFloat(const StatId* id, const float* val, const uint64_t* flags) {
    if (!g_replaying.load(std::memory_order_acquire) && id && val && std::isfinite(*val)) {
        float oldVal = 0.0f;
        if (readOldFloat(id, &oldVal) && std::fabs(oldVal - *val) > 1e-6f)
            pushEntry({g_now.load(std::memory_order_relaxed), Op::SetFloat, *id, 0, oldVal, flags ? *flags : 1ull});
    }
    g_setFloat(id, val, flags);
}

PV_WIN64 void onIncFloat(const StatId* id, const float* delta, const uint64_t* flags) {
    if (!g_replaying.load(std::memory_order_acquire) && id && delta && std::isfinite(*delta) && std::fabs(*delta) > 1e-6f)
        pushEntry({g_now.load(std::memory_order_relaxed), Op::IncFloat, *id, 0, *delta, flags ? *flags : 1ull});
    g_incFloat(id, delta, flags);
}

// Reads the behavior/progression integer score slots from the progression object (0xA94B7A8 -> +0x140 -> +0x30/+0x40/+0x50).
// Each table is an open-addressed hash table of 0x90-byte groups (16 control bytes where 0x80 = empty, then 16 slots of {u32 key, i32 val}).
int readProgressionScoresGuarded(uint8_t* game, ScoreSlot* out, int cap) {
    PV_TRY {
        uint8_t* obj = *reinterpret_cast<uint8_t**>(game + kProgressionGlobal);
        if (!obj) return 0;
        uint8_t* sub = *reinterpret_cast<uint8_t**>(obj + 0x140);
        if (!sub) return 0;
        int n = 0;
        for (size_t off : {size_t(0x28), size_t(0x38), size_t(0x48)}) {
            const uint32_t groups = *reinterpret_cast<uint32_t*>(sub + off);
            uint8_t* base = *reinterpret_cast<uint8_t**>(sub + off + 8);
            if (!base || groups == 0 || groups > 16) continue;
            for (uint32_t g = 0; g < groups && n < cap; g++) {
                uint8_t* grp = base + static_cast<size_t>(g) * 0x90;
                for (int i = 0; i < 16 && n < cap; i++) {
                    if (grp[i] == 0x80) continue;
                    int32_t* valPtr = reinterpret_cast<int32_t*>(grp + 0x10 + i * 8 + 4);
                    out[n++] = {valPtr, *valPtr};
                }
            }
        }
        return n;
    } PV_EXCEPT (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

bool writeScoreGuarded(int32_t* addr, int32_t val) {
    PV_TRY {
        if (*addr == val) return false;
        *addr = val;
        return true;
    } PV_EXCEPT (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}  // namespace

bool install(HMODULE module) {
    size_t size = 0;
    if (getGameVersion() != 1794606036 || !(g_game = static_cast<uint8_t*>(getGameImage(&size)))) return false;
    g_hasGetInt = !memcmp(g_game + kGetInt, "\x56\x48\x83\xec\x20", 5);
    g_hasGetFloat = !memcmp(g_game + kGetFloat, "\x56\x48\x83\xec\x20", 5);
    const int h1 = hookInstall(module, g_game + kSetInt, reinterpret_cast<void*>(&onSetInt), reinterpret_cast<void**>(&g_setInt), kStatPrologue, 12);
    const int h2 = hookInstall(module, g_game + kIncInt, reinterpret_cast<void*>(&onIncInt), reinterpret_cast<void**>(&g_incInt), kStatPrologue, 12);
    const int h3 = hookInstall(module, g_game + kSetFloat, reinterpret_cast<void*>(&onSetFloat), reinterpret_cast<void**>(&g_setFloat), kStatPrologue, 12);
    const int h4 = hookInstall(module, g_game + kIncFloat, reinterpret_cast<void*>(&onIncFloat), reinterpret_cast<void**>(&g_incFloat), kStatPrologue, 12);
    return h1 > 0 || h2 > 0 || h3 > 0 || h4 > 0;
}

void clock(double now) { g_now.store(now, std::memory_order_relaxed); }

void recordWorld(double now) {
    if (!g_world.empty() && now - g_world.back().t < 0.25) return;
    WorldSnap snap;
    snap.t = now;
    double v = 0;
    if (gameFieldGet(Entity{}, "relationship.value", &v)) snap.hasRel = true, snap.relValue = v;
    if (gameFieldGet(Entity{}, "police.heat_tier", &v)) snap.hasHeat = true, snap.heatTier = v;
    if (g_game) {
        ScoreSlot buf[64];
        const int n = readProgressionScoresGuarded(g_game, buf, 64);
        if (n > 0) snap.scores.assign(buf, buf + n);
    }
    g_world.push_back(std::move(snap));
    while (!g_world.empty() && g_world.front().t < now - kHistorySeconds - 1.0) g_world.pop_front();
}

void clear() {
    std::lock_guard<std::mutex> lock(g_lock);
    g_log.clear();
    g_world.clear();
}

int rewindTo(double cursor) {
    int undone = 0;
    std::vector<Entry> toUndo;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        while (!g_log.empty() && g_log.back().t > cursor) {
            toUndo.push_back(g_log.back());
            g_log.pop_back();
        }
    }
    g_replaying.store(true, std::memory_order_release);
    for (const Entry& e : toUndo) {
        if (e.op == Op::SetInt && g_setInt) {
            g_setInt(&e.id, &e.iVal, &e.flags);
            undone++;
        } else if (e.op == Op::IncInt && g_incInt) {
            const int32_t neg = -e.iVal;
            g_incInt(&e.id, &neg, &e.flags);
            undone++;
        } else if (e.op == Op::SetFloat && g_setFloat) {
            g_setFloat(&e.id, &e.fVal, &e.flags);
            undone++;
        } else if (e.op == Op::IncFloat && g_incFloat) {
            const float neg = -e.fVal;
            g_incFloat(&e.id, &neg, &e.flags);
            undone++;
        }
    }
    g_replaying.store(false, std::memory_order_release);

    while (g_world.size() > 1 && g_world.back().t > cursor) g_world.pop_back();
    if (!g_world.empty()) {
        const WorldSnap& then = g_world.back();
        double cur = 0;
        if (then.hasRel && gameFieldGet(Entity{}, "relationship.value", &cur) && std::fabs(cur - then.relValue) > 0.5) {
            if (gameFieldSet(Entity{}, "relationship.value", then.relValue)) undone++;
        }
        if (then.hasHeat && then.heatTier < 0.5 && gameFieldGet(Entity{}, "police.heat_tier", &cur) && cur >= 0.5) {
            if (gameFieldSet(Entity{}, "police.heat_tier", 0.0)) undone++;
        }
        for (const ScoreSlot& s : then.scores)
            if (s.addr && writeScoreGuarded(s.addr, s.val)) undone++;
    }
    return undone;
}

}  // namespace stats
