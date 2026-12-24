#include "main.h"

#include "poses.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

namespace poses {
namespace {

// Once a frame for each skeleton the game turns the animation into bones (kPass), then runs secondary expressions /
// hair / cloth controllers (kPostPass). A skeleton's memory (+0) holds, for its N bones (+0x1D8): N local rows
// (against their parent), the root, N object-space rows (against the entity), then for each bone of the model the row
// it is in or -1. A row is a turn (x, y, z, w), a place and a scale, 16 bytes each.
// A vehicle's wheels are turned later still, by kWheels (its wheel component), straight into the skeleton: whatever was
// written there before is lost.
constexpr size_t kWheels = 0x4E2A0D0;
// kEntityOf: any entity from its handle. The one next to the bone natives, 0x526E340, only knows peds.
constexpr size_t kPass = 0x4DA5740, kPostPass = 0x4EECDC0, kEntityOf = 0x4372D0, kSkeletonOf = 0x4E258A0;
constexpr size_t kCount = 0x1D8, kParts = 0x14, kPart = 0x18, kPartBones = 0x6C, kRow = 48;
constexpr int kMaxBones = 1024, kMaxParts = 47;
constexpr uint16_t kNoBone = 0xFFFFu;
constexpr float kScalePack = 4096.0f;

using Pass = void (*)(uint8_t*, void*, void*);
using PostPass = void (*)(void*, float, void*);
using Wheels = void (*)(uint8_t*);
struct Held {
    std::shared_ptr<const Pose> pose;
    float weight;
};
using Table = std::unordered_map<const uint8_t*, Held>;

uint8_t* g_game;
Pass g_pass;
PostPass g_postPass;
Wheels g_wheels;
Table g_next, g_shown;
std::shared_mutex g_lock;
std::atomic<bool> g_any{false};
std::atomic<int> g_passes, g_applied, g_remapped, g_other, g_wheeled;
thread_local uint8_t* t_lastSkeleton = nullptr;

float* locals(uint8_t* skeleton) {
    return reinterpret_cast<float*>(*reinterpret_cast<uint8_t**>(skeleton));
}

float* rows(uint8_t* skeleton, int count) {
    return reinterpret_cast<float*>(*reinterpret_cast<uint8_t**>(skeleton) + (count + 1) * kRow);
}

// Total model bones, per-part ranges and a hash of the exact parts list (pointer + bone count per part).
int readParts(uint8_t* skeleton, PartRef* outParts, int* outPartCount, uint32_t* outPartsHash) {
    int bones = 0, written = 0;
    const int parts = *reinterpret_cast<int*>(skeleton + kParts);
    uint32_t h = 2166136261u ^ static_cast<uint32_t>(parts);
    h *= 16777619u;
    for (int i = 0; i < parts && i < kMaxParts; i++) {
        uint8_t* part = *reinterpret_cast<uint8_t**>(skeleton + kPart + i * 8);
        const uint16_t n = *reinterpret_cast<uint16_t*>(part + kPartBones);
        const uintptr_t p = reinterpret_cast<uintptr_t>(part);
        h = (h ^ static_cast<uint32_t>(p) ^ static_cast<uint32_t>(p >> 32)) * 16777619u;
        h = (h ^ n) * 16777619u;
        if (outParts && bones <= 4096) outParts[written++] = {p, static_cast<uint16_t>(bones), n};
        bones += n;
    }
    if (outPartCount) *outPartCount = written;
    *outPartsHash = h;
    return std::min(bones, 4096);
}

const uint16_t* mapOf(uint8_t* skeleton, int count) {
    return reinterpret_cast<const uint16_t*>(*reinterpret_cast<uint8_t**>(skeleton) + (2 * count + 1) * kRow);
}

uint32_t layoutOf(const uint16_t* map, int bones) {
    uint32_t hash = 2166136261u;
    for (int i = 0; i < bones; i++) hash = (hash ^ map[i]) * 16777619u;
    return hash;
}

int16_t pack(float v) { return static_cast<int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767)); }
int16_t packScale(float v) { return static_cast<int16_t>(std::lround(std::clamp(v, -7.9f, 7.9f) * kScalePack)); }

bool validRow(const float* row) {
    for (int k = 0; k < 11; k++)
        if (k != 7 && !std::isfinite(row[k])) return false;
    const float q2 = row[0] * row[0] + row[1] * row[1] + row[2] * row[2] + row[3] * row[3];
    if (q2 < 0.25f || q2 > 2.0f) return false;
    if (std::fabs(row[4]) > 100.0f || std::fabs(row[5]) > 100.0f || std::fabs(row[6]) > 100.0f) return false;
    return true;
}

uint8_t* skeletonOf(const Entity& e) {
    void* entity = reinterpret_cast<void* (*)(const Entity*)>(g_game + kEntityOf)(&e);
    return entity ? reinterpret_cast<uint8_t* (*)(void*)>(g_game + kSkeletonOf)(entity) : nullptr;
}

// No objects with destructors in here: it has to survive a skeleton that goes away while it is read.
int copyBones(const Entity& e, Bone* outObj, Bone* outLoc, uint16_t* rowToBone, PartRef* outParts, int* outPartCount,
              uint32_t* layout, uint32_t* partsHash) {
    __try {
        uint8_t* skeleton = skeletonOf(e);
        if (!skeleton) return 0;
        const int count = *reinterpret_cast<int*>(skeleton + kCount);
        if (count <= 0 || count > kMaxBones || !*reinterpret_cast<uint8_t**>(skeleton)) return 0;
        const int bones = readParts(skeleton, outParts, outPartCount, partsHash);
        const uint16_t* map = mapOf(skeleton, count);
        *layout = layoutOf(map, bones);
        for (int i = 0; i < count; i++) rowToBone[i] = kNoBone;
        for (int b = 0; b < bones; b++) {
            const uint16_t r = map[b];
            if (r < static_cast<uint16_t>(count)) rowToBone[r] = static_cast<uint16_t>(b);
        }
        const float* obj = rows(skeleton, count);
        const float* loc = locals(skeleton);
        for (int i = 0; i < count; i++, obj += kRow / 4, loc += kRow / 4) {
            // A part just put in a hand can hold garbage for a frame: that bone alone is left to the game.
            if (!validRow(obj) || !validRow(loc)) {
                outObj[i] = outLoc[i] = kUnread;
                continue;
            }
            outObj[i] = {{pack(obj[0]), pack(obj[1]), pack(obj[2]), pack(obj[3])},
                         {obj[4], obj[5], obj[6]},
                         {packScale(obj[8]), packScale(obj[9]), packScale(obj[10])}};
            outLoc[i] = {{pack(loc[0]), pack(loc[1]), pack(loc[2]), pack(loc[3])},
                         {loc[4], loc[5], loc[6]},
                         {packScale(loc[8]), packScale(loc[9]), packScale(loc[10])}};
        }
        return count;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

uint8_t* skeletonGuarded(const Entity& e) {
    __try {
        return skeletonOf(e);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

inline void blendRow(float* row, const Bone& b, float weight, float w) {
    if (unread(b)) return;
    float dot = 0, length = 0;
    for (int k = 0; k < 4; k++) dot += row[k] * b.q[k];
    const float side = dot < 0 ? -w : w;
    for (int k = 0; k < 4; k++) row[k] = row[k] * (1 - weight) + b.q[k] * side, length += row[k] * row[k];
    length = std::sqrt(length);
    if (length > 0) for (int k = 0; k < 4; k++) row[k] /= length;
    for (int k = 0; k < 3; k++) {
        row[4 + k] += (b.p[k] - row[4 + k]) * weight;
        const float targetScale = b.s[k] / kScalePack;
        row[8 + k] += (targetScale - row[8 + k]) * weight;
    }
}

std::shared_ptr<const std::vector<uint16_t>> cachedBoneIds(uint32_t layout, const uint16_t* rowToBone, int count) {
    static std::unordered_map<uint64_t, std::shared_ptr<const std::vector<uint16_t>>> cache;
    const uint64_t key = (static_cast<uint64_t>(layout) << 16) | static_cast<uint16_t>(count);
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    if (cache.size() >= 512) cache.clear();
    auto ids = std::make_shared<std::vector<uint16_t>>(rowToBone, rowToBone + count);
    cache.emplace(key, ids);
    return ids;
}

std::shared_ptr<const std::vector<PartRef>> cachedParts(uint32_t partsHash, const PartRef* parts, int count) {
    static std::unordered_map<uint64_t, std::shared_ptr<const std::vector<PartRef>>> cache;
    const uint64_t key = (static_cast<uint64_t>(partsHash) << 8) | static_cast<uint8_t>(count);
    const auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    if (cache.size() >= 512) cache.clear();
    auto vec = std::make_shared<std::vector<PartRef>>(parts, parts + count);
    cache.emplace(key, vec);
    return vec;
}

bool applyHeld(uint8_t* skeleton, const Pose* pose, float weight, bool countStats) {
    if (!pose) return false;
    const int count = *reinterpret_cast<int*>(skeleton + kCount);
    if (count <= 0 || count > kMaxBones || !*reinterpret_cast<uint8_t**>(skeleton)) return false;
    PartRef curParts[kMaxParts];
    int curPartCount = 0;
    uint32_t curPartsHash = 0;
    const int bones = readParts(skeleton, curParts, &curPartCount, &curPartsHash);
    const uint16_t* map = mapOf(skeleton, count);
    const float w = weight / 32767.0f;
    float* base = rows(skeleton, count);
    float* locBase = locals(skeleton);
    const bool hasLocals = pose->locals.size() == pose->bones.size();
    if (count == static_cast<int>(pose->bones.size()) && curPartsHash == pose->partsHash && layoutOf(map, bones) == pose->layout) {
        if (countStats) g_applied++;
        float* row = base;
        for (const Bone& b : pose->bones) {
            blendRow(row, b, weight, w);
            row += kRow / 4;
        }
        if (hasLocals) {
            float* lrow = locBase;
            for (const Bone& b : pose->locals) {
                blendRow(lrow, b, weight, w);
                lrow += kRow / 4;
            }
        }
        return true;
    }
    // Safe per-part remap: handles both LOD changes (same parts, fewer active rows) AND attached/detached props or
    // held weapons/grenades (a part added or removed). Each matching part (same part pointer & bone count) is applied
    // atomically only if 100% of its currently active rows exist in the recorded pose, preventing partial-mesh stretching
    // while keeping body/arm/hair animations running backwards across grenade throws and weapon switches.
    if (pose->boneIds && pose->parts && pose->boneIds->size() == pose->bones.size()) {
        // Build recorded bone-id -> recorded row index table (stack-allocated, max 4096).
        uint16_t recBoneToRow[4096];
        const auto& recParts = *pose->parts;
        int recTotalBones = 0;
        for (const PartRef& rp : recParts) recTotalBones = std::max<int>(recTotalBones, rp.startBone + rp.boneCount);
        recTotalBones = std::min(recTotalBones, 4096);
        for (int b = 0; b < recTotalBones; b++) recBoneToRow[b] = kNoBone;
        const auto& ids = *pose->boneIds;
        for (size_t i = 0; i < ids.size(); i++)
            if (ids[i] < static_cast<uint16_t>(recTotalBones)) recBoneToRow[ids[i]] = static_cast<uint16_t>(i);

        uint16_t srcForRow[kMaxBones];
        for (int r = 0; r < count; r++) srcForRow[r] = kNoBone;
        int partsMatched = 0, rowsMatched = 0;
        for (int cp = 0; cp < curPartCount; cp++) {
            const PartRef& cur = curParts[cp];
            const PartRef* rec = nullptr;
            for (const PartRef& rp : recParts) {
                if (rp.ptr == cur.ptr && rp.boneCount == cur.boneCount) { rec = &rp; break; }
            }
            if (!rec) continue;
            // Verify 100% of this part's currently active rows are covered in the recorded pose before writing any of it.
            bool partComplete = true;
            int partActive = 0;
            for (int lb = 0; lb < cur.boneCount; lb++) {
                const int curBid = cur.startBone + lb;
                if (curBid >= bones) break;
                const uint16_t curRow = map[curBid];
                if (curRow >= static_cast<uint16_t>(count)) continue;
                partActive++;
                const int recBid = rec->startBone + lb;
                if (recBid >= recTotalBones || recBoneToRow[recBid] == kNoBone) { partComplete = false; break; }
            }
            if (!partComplete || partActive == 0) continue;
            for (int lb = 0; lb < cur.boneCount; lb++) {
                const int curBid = cur.startBone + lb;
                if (curBid >= bones) break;
                const uint16_t curRow = map[curBid];
                if (curRow >= static_cast<uint16_t>(count)) continue;
                const uint16_t recRow = recBoneToRow[rec->startBone + lb];
                if (srcForRow[curRow] == kNoBone) {
                    srcForRow[curRow] = recRow;
                    rowsMatched++;
                }
            }
            partsMatched++;
        }
        // Require at least Part 0 (or all current rows when partsHash matches) to have matched completely.
        const bool sameParts = curPartsHash == pose->partsHash;
        if (rowsMatched > 0 && (sameParts ? rowsMatched == count : partsMatched > 0)) {
            for (int r = 0; r < count; r++) {
                const uint16_t src = srcForRow[r];
                if (src == kNoBone) continue;
                blendRow(base + static_cast<size_t>(r) * (kRow / 4), pose->bones[src], weight, w);
                if (hasLocals) blendRow(locBase + static_cast<size_t>(r) * (kRow / 4), pose->locals[src], weight, w);
            }
            if (countStats) g_applied++, g_remapped++;
            return true;
        }
    }
    if (countStats) g_other++;
    return false;
}

void onPass(uint8_t* skeleton, void* output, void* places) {
    t_lastSkeleton = nullptr;
    g_pass(skeleton, output, places);
    g_passes++;
    if (!g_any) return;
    Held held;
    {
        std::shared_lock<std::shared_mutex> lock(g_lock);
        const auto it = g_shown.find(skeleton);
        if (it == g_shown.end()) return;
        held = it->second;
    }
    if (applyHeld(skeleton, held.pose.get(), held.weight, true)) t_lastSkeleton = skeleton;
}

void onPostPass(void* animComp, float dt, void* ctx) {
    uint8_t* skel = t_lastSkeleton;
    t_lastSkeleton = nullptr;
    g_postPass(animComp, dt, ctx);
    if (!skel || !g_any) return;
    Held held;
    {
        std::shared_lock<std::shared_mutex> lock(g_lock);
        const auto it = g_shown.find(skel);
        if (it == g_shown.end()) return;
        held = it->second;
    }
    applyHeld(skel, held.pose.get(), held.weight, false);
}

uint8_t* skeletonOfWheels(uint8_t* wheels) {
    __try {
        auto* entity = reinterpret_cast<void*>(*reinterpret_cast<uintptr_t*>(wheels + 8) & ~uintptr_t(0xF));
        return entity ? reinterpret_cast<uint8_t* (*)(void*)>(g_game + kSkeletonOf)(entity) : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void onWheels(uint8_t* wheels) {
    g_wheels(wheels);
    if (!g_any) return;
    uint8_t* skeleton = skeletonOfWheels(wheels);
    Held held;
    {
        std::shared_lock<std::shared_mutex> lock(g_lock);
        const auto it = g_shown.find(skeleton);
        if (it == g_shown.end()) return;
        held = it->second;
    }
    if (applyHeld(skeleton, held.pose.get(), held.weight, false)) g_wheeled++;
}

}  // namespace

bool install(HMODULE module) {
    size_t size = 0;
    if (getGameVersion() != 1794606036 || !(g_game = static_cast<uint8_t*>(getGameImage(&size)))) return false;
    if (memcmp(g_game + kEntityOf, "\x41\x57\x41\x56\x41\x54\x56\x57\x53\x48\x83\xec\x38", 13) || memcmp(g_game + kSkeletonOf, "\x56\x48\x83\xec\x20\x48\x89\xce\xe8", 9)) return false;
    if (hookInstall(module, g_game + kPass, reinterpret_cast<void*>(&onPass), reinterpret_cast<void**>(&g_pass),
                    "\x41\x57\x41\x56\x41\x55\x41\x54\x56\x57\x55\x53", 12) <= 0)
        return false;
    // Optional post-pass hook: re-applies the held pose after secondary controllers/hair/expressions run on the skeleton.
    hookInstall(module, g_game + kPostPass, reinterpret_cast<void*>(&onPostPass), reinterpret_cast<void**>(&g_postPass),
                "\x41\x56\x56\x57\x53\x48\x83\xec\x78\xc5\xf8\x29", 12);
    hookInstall(module, g_game + kWheels, reinterpret_cast<void*>(&onWheels), reinterpret_cast<void**>(&g_wheels),
                "\x41\x57\x41\x56\x41\x54\x56\x57\x55\x53\xb8\xa0", 12);
    return true;
}

std::shared_ptr<const Pose> read(const Entity& e) {
    static Bone objBones[kMaxBones];
    static Bone locBones[kMaxBones];
    static uint16_t rowToBone[kMaxBones];
    static PartRef parts[kMaxParts];
    if (!g_pass) return nullptr;
    auto pose = std::make_shared<Pose>();
    int partCount = 0;
    const int count = copyBones(e, objBones, locBones, rowToBone, parts, &partCount, &pose->layout, &pose->partsHash);
    if (!count) return nullptr;
    pose->bones.assign(objBones, objBones + count);
    pose->locals.assign(locBones, locBones + count);
    pose->boneIds = cachedBoneIds(pose->layout, rowToBone, count);
    pose->parts = cachedParts(pose->partsHash, parts, partCount);
    return pose;
}

void hold(const Entity& e, std::shared_ptr<const Pose> pose, float weight) {
    if (!g_pass || !pose) return;
    if (const uint8_t* skeleton = skeletonGuarded(e)) g_next[skeleton] = {std::move(pose), weight};
}

static void applyDirectGuarded(uint8_t* skeleton, const Pose* pose) {
    __try {
        applyHeld(skeleton, pose, 1.0f, true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void applyDirect(const Entity& e, const std::shared_ptr<const Pose>& pose) {
    if (!g_pass || !pose) return;
    if (uint8_t* skeleton = skeletonGuarded(e)) applyDirectGuarded(skeleton, pose.get());
}

void show() {
    std::unique_lock<std::shared_mutex> lock(g_lock);
    g_shown.swap(g_next);
    g_next.clear();
    g_any = !g_shown.empty();
}

Stats stats() { return {g_passes.exchange(0), g_applied.exchange(0), g_remapped.exchange(0), g_other.exchange(0), g_wheeled.exchange(0)}; }

}  // namespace poses
