// Rewind: hold L3 + R3 (or Page Down) and the last 15 seconds run backwards. Offline story mode, ViceHook 0.31.0 or newer.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>

#include "audio.h"
#include "effect.h"
#include "explosions.h"
#include "natives.h"
#include "particles.h"
#include "poses.h"
#include "stats.h"
#include "police.h"
#include "clothes.h"
#include "tasks.h"
#include "timeline.h"
#include "world.h"

namespace {

constexpr double kSampleClose = 0.05;    // 20 Hz for everything close (<= 45 m) and moved objects
constexpr double kSampleMid = 0.12;      // ~8 Hz for medium distance (45..100 m)
constexpr double kSampleFar = 0.30;      // ~3 Hz for distant traffic/peds (100..200 m)
constexpr float kCloseRadius = 45.0f;
constexpr float kMidRadius = 100.0f;
constexpr float kPoseRadius = 80.0f;     // bones aren't visible further than this
constexpr double kSampleRest = 0.4;      // objects that lie still: less than kGone, or they would seem to have left
constexpr double kListSeconds = 0.5;     // between two looks at who is around
constexpr double kDamageSeconds = 0.25;  // tyres, doors, windows and detachable parts, unless something just hit
constexpr double kBudgetMs = 1.0;        // of recording a frame
constexpr double kFarBudgetMs = 0.3;     // of that, what the distant ones get at least
constexpr double kRewindSpeed = 1.0;     // seconds of the past for each second the buttons are held: time times -1
constexpr double kHoldSeconds = 0.3;     // so that running and looking back at the same time does nothing
constexpr double kEaseSeconds = 0.25;    // from the recorded pose to the game's own afterwards
constexpr float kRadius = 200.0f;        // metres around the player
constexpr float kObjectRadius = 80.0f;   // the same for bins, signs, fences and the like
constexpr float kWorldSpeed = 0.1f;      // slows what the mod can't move back
constexpr float kRailLimit = 600.0f;     // metres a second of the game's slowed time
constexpr int kTries = 20;               // a native that doesn't do its job is not called for ever
constexpr float kSamePlace = 0.05f;
constexpr float kStillMove = 0.01f;      // skip redundant native calls when a frozen vehicle/object hasn't moved
constexpr float kStillTurn = 0.005f;
constexpr float kStanding = 0.97f;       // how high above the ground the middle of somebody on their feet is
constexpr float kKeepFallDrop = 0.35f;   // only replay a fall on release when genuinely down, not while mostly upright
constexpr double kUpSeconds = 0.5;       // brief hand-off once standing up from a recorded fall
constexpr double kSlowEase = 0.8;        // when the recording ends while still down
constexpr float kFire = 15.0f;  // metres around an undone explosion where fires go out
constexpr float kScorch = 8.0f, kBlood = 2.0f;  // metres around an explosion, and around a body, cleared of marks
constexpr double kPushSeconds = 0.15;    // after letting go, cars that did not take their speed get it again
constexpr double kStartSeconds = 1.5;     // after letting go, engines that ran then and stall are started again
constexpr double kPoliceSeconds = 0.25;  // between two looks at what the police know
constexpr int kFocus = 1;  // of the special abilities
constexpr double kPoliceStep = 0.1, kPoliceHold = 1.5, kCalm = 1.0, kWatch = 30;
constexpr double kWipeStep = 0.2, kWipe = 3;
constexpr float kCarMoves = 2.0f;       // metres a second: on the move
constexpr float kDoorMoved = 0.03f;
constexpr uint32_t kTint = 0;             // among the screen effects: the colours a script changed
constexpr Hash kScriptCam = 0x019286A9;     // DEFAULT_SCRIPTED_CAMERA
constexpr double kViewBlend = 0.4;       // from the player's own view to the one of then
constexpr int kViewBackMs = 700;         // and back, once let go
constexpr float kSameSpot = 6.0f;        // two cars closer than this would be one in the other
constexpr double kNotYet = 1.0;          // a car first seen this much later than now had not come yet
constexpr int kTyres = 8, kDoors = kDoorCount, kWindows = 8;
constexpr WORD kLeftStick = 0x0040, kRightStick = 0x0080, kStart = 0x0010;  // XINPUT_GAMEPAD_*

// All that is on or off on a vehicle: noted with its damage, and put back where it differs. A new one is a line here.
struct Switch { int (*read)(Entity); void (*write)(Entity, int); };
constexpr Switch kSwitch[kSwitches] = {
    {[](Entity e) -> int { return world::engineOn(e); }, [](Entity e, int on) { VEHICLE::SET_VEHICLE_ENGINE_ON(e, on, TRUE, FALSE); }},
    {[](Entity e) -> int { return VEHICLE::IS_VEHICLE_SIREN_ON(e) != 0; }, [](Entity e, int on) { VEHICLE::SET_VEHICLE_SIREN(e, on); }},
    {[](Entity e) -> int { return VEHICLE::IS_VEHICLE_ALARM_ACTIVATED(e) != 0; }, [](Entity e, int on) { VEHICLE::SET_VEHICLE_ALARM(e, on); }},
    {[](Entity e) -> int { return VEHICLE::GET_VEHICLE_DOOR_LOCK_STATUS(e); }, [](Entity e, int lock) { VEHICLE::SET_VEHICLE_DOORS_LOCKED(e, lock); }},
};

struct Around { Entity e; int kind; float distSq; };
struct Live {
    bool isVehicle = false, isObject = false, isProjectile = false, frozen = false, gameFrozen = false, revived = false, gone = false, hidden = false;
    int reviveTries = 0, fixTries = 0, seatTries = 0;
    bool repaired = false;  // vehicles
    float dents = 0;        // vehicles: body health its present dents stand for
    bool mounted = false;  // objects: back on what they hung on, which carries them
    bool debris = false;  // a piece of OWNER: not there before it was torn off, nor once the owner is whole again
    Entity owner;
    State damage;  // vehicles: as it is now. Nothing but this mod changes it during a rewind, so it is read once
    bool hasApplied = false;
    Vector3 lastPos, lastRot;
};
struct Active {
    Entity e;
    const Timeline::Track* track = nullptr;
    Live live;
};
struct Moment {  // of the world, not of an entity
    double t;
    int hours, minutes, seconds;
    std::shared_ptr<const police::Known> police;
    std::shared_ptr<const clothes::Look> clothes;
};
struct AmmoCount { Hash type; int total; };
struct Loadout {
    double t = 0;
    Hash weapon = 0;
    Hash ammoType = 0;
    uint32_t guid[4] = {};
    bool hasGuid = false;
    int clip = -1;
    std::vector<AmmoCount> ammos;
};
struct BulletTrack {
    uintptr_t key = 0;
    double tStart = 0, tEnd = 0;
    Vector3 start, end;  // start = gun muzzle, end = impact point
    bool decalCleared = false;
};
struct GhostProj {
    Entity obj;
    const Timeline::Track* track = nullptr;
    bool visible = false;
};
struct BrokenRef {
    uint32_t ref = 0x1FFFFu;
    double t = 0;
    bool fixed = false;
};

HMODULE g_module;
std::atomic<bool> g_key{false};
Timeline g_timeline;
std::deque<Moment> g_moments;
std::deque<Loadout> g_loadout;
std::deque<BulletTrack> g_bullets;
std::vector<GhostProj> g_ghosts;
std::vector<BrokenRef> g_brokenRefs;
int g_staticMended = 0, g_staticUnseen = 0;
std::vector<Hash> g_seenAmmoTypes;
std::vector<Around> g_around;  // sorted closest first
std::vector<Vector3> g_putOut;  // explosions undone in this rewind
std::set<Entity, EntityOrder> g_whole;  // vehicles made whole in this rewind: their torn-off pieces go
std::set<Entity, EntityOrder> g_hung;  // vehicles seen hanging on another: they were there before their track
std::vector<Active> g_active;  // flat list of live entities during a rewind (vehicles first)
struct Ease { std::shared_ptr<const Pose> pose; double left, total; };
std::map<Entity, Ease, EntityOrder> g_easing;  // let go: from the recorded pose to the game's own
struct Push { Entity e; Vector3 vel; };
std::vector<Push> g_push;  // cars just let go, until G_PUSHUNTIL
struct Start { Entity e; float fuel; double again; };
std::vector<Start> g_starts;  // cars just let go whose engine must run, until G_STARTUNTIL
double g_startUntil = 0;
float g_worstJump = 0;  // metres an object went in one frame of this rewind
uint32_t g_noStart = 0;  // the reasons not to start that had to be lifted
double g_pushUntil = 0;
std::shared_ptr<const police::Known> g_police;  // what the police knew at the moment let go, held until G_POLICEUNTIL
double g_policeUntil = 0;
int g_starCap = -1;  // the most stars there can be, to give back: none at all for a moment (-1: as usual)
double g_calmUntil = 0, g_watchUntil = 0, g_letGoAt = 0;  // of G_CLOCK
double g_wipeUntil = 0;  // of G_CLOCK: the marks of undone explosions are still wiped
std::shared_ptr<const clothes::Look> g_clothes;  // what to be wearing again, until it is on
Timeline g_falls;  // let go in the middle of a fall: the rest of it, which plays on
Ped g_player;
double g_effectAt = 0;  // when the look of the rewind was last moved on
int g_undone = 0;      // explosions that never happened after the last rewind
int g_projUndone = 0;  // thrown/fired projectiles removed because we rewound before launch
int g_bulletsDrawn = 0;
std::deque<Shot> g_shots;  // what the screen showed, each frame
std::vector<Seen> g_effects;  // on the screen, and when
int g_effectsUndone = 0, g_marksUndone = 0, g_burnsUndone = 0;
Shot g_viewFrom{};         // what it showed when the view of then took over, at G_VIEWSINCE
double g_viewSince = -1;   // not taken over: -1
Entity g_seatNow;          // what the player sat in when the rewind started
int g_cam = -1;
double g_cursor = 0;   // the moment the rewind shows
double g_clock = 0;
double g_sampleMs = 0, g_worstMs = 0;
double g_applyMs = 0, g_worstApplyMs = 0;
bool g_rewinding = false, g_smoke = false, g_bones = false, g_blasts = false, g_bulletHook = false, g_audio = false, g_stats = false;

double now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

void onKey(DWORD key, WORD, BYTE, BOOL, BOOL, BOOL, BOOL isUp) {
    if (key == VK_NEXT) g_key = !isUp;
}

bool seated(Ped ped, Vehicle vehicle) { return vehicle.valid() && PED::IS_PED_SITTING_IN_VEHICLE(ped, vehicle); }

// natives.h mistyped the 64-bit GUID pointer parameter of these two natives as int/Hash; invoke with exact pointer args.
bool getHeldWeaponGuid(Ped ped, uint32_t outGuid[4]) {
    memset(outGuid, 0, 16);
    if (!vh::invoke<BOOL>(0xA71ADD9A96D61DDEull, ped, reinterpret_cast<Any>(outGuid), 0, FALSE)) return false;
    return (outGuid[0] | outGuid[1] | outGuid[2] | outGuid[3]) != 0;
}

bool setWeaponClipByGuid(Ped ped, const uint32_t guid[4], int clip) {
    uint32_t copy[4];
    memcpy(copy, guid, 16);
    return vh::invoke<BOOL>(0x29A34B68232D56CBull, ped, reinterpret_cast<Any>(copy), clip) != FALSE;
}

uint64_t entityModelKey(Entity e) {
    return vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, e);
}

bool worldToScreen(const Vector3& p, float* sx, float* sy) {
    float x = 0, y = 0;
    if (!GRAPHICS::GET_SCREEN_COORD_FROM_WORLD_COORD(p, reinterpret_cast<Any>(&x), reinterpret_cast<Any>(&y))) return false;
    if (x < -0.05f || x > 1.05f || y < -0.05f || y > 1.05f) return false;
    *sx = x, *sy = y;
    return true;
}

Vector3 lerp3(const Vector3& a, const Vector3& b, float t) {
    return Vector3{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

float distSq(const Vector3& a, const Vector3& b) {
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return x * x + y * y + z * z;
}

double sampleInterval(const Around& a) {
    if (a.kind == VH_WORLD_OBJECTS || a.distSq <= kCloseRadius * kCloseRadius) return kSampleClose;
    if (a.distSq <= kMidRadius * kMidRadius) return kSampleMid;
    return kSampleFar;
}

bool samePoseTransform(const Live& live, const Vector3& pos, const Vector3& rot) {
    if (!live.hasApplied) return false;
    if (distSq(live.lastPos, pos) > kStillMove * kStillMove) return false;
    return std::fabs(angleDelta(live.lastRot.x, rot.x)) <= kStillTurn &&
           std::fabs(angleDelta(live.lastRot.y, rot.y)) <= kStillTurn &&
           std::fabs(angleDelta(live.lastRot.z, rot.z)) <= kStillTurn;
}

// ---- Recording ----

void recordLoadout() {
    if (!g_loadout.empty() && g_clock - g_loadout.back().t < kSampleClose) return;
    Loadout lo;
    lo.t = g_clock;
    lo.weapon = WEAPON::_GET_PED_CURRENT_HELD_WEAPON(g_player);
    if (lo.weapon != 0) {
        lo.ammoType = WEAPON::GET_PED_AMMO_TYPE_FROM_WEAPON(g_player, lo.weapon);
        if (lo.ammoType != 0 && std::find(g_seenAmmoTypes.begin(), g_seenAmmoTypes.end(), lo.ammoType) == g_seenAmmoTypes.end()) {
            if (g_seenAmmoTypes.size() < 24) g_seenAmmoTypes.push_back(lo.ammoType);
        }
        lo.hasGuid = getHeldWeaponGuid(g_player, lo.guid);
        int clip = 0;
        if (WEAPON::_GET_AMMO_IN_CLIP_BY_INVENTORY_UID(g_player, reinterpret_cast<Any>(&clip), lo.hasGuid ? reinterpret_cast<Any>(lo.guid) : 0))
            lo.clip = clip;
    }
    lo.ammos.reserve(g_seenAmmoTypes.size());
    for (const Hash at : g_seenAmmoTypes) lo.ammos.push_back({at, WEAPON::GET_PED_AMMO_BY_TYPE(g_player, at)});
    g_loadout.push_back(std::move(lo));
    while (!g_loadout.empty() && g_loadout.front().t < g_clock - kHistorySeconds - 1) g_loadout.pop_front();
}

void applyLoadout(double cursor) {
    if (g_loadout.empty()) return;
    const auto next = std::upper_bound(g_loadout.begin(), g_loadout.end(), cursor, [](double t, const Loadout& l) { return t < l.t; });
    const Loadout& then = next == g_loadout.begin() ? g_loadout.front() : *(next - 1);
    for (const AmmoCount& a : then.ammos) {
        if (a.type == 0) continue;
        const int cur = WEAPON::GET_PED_AMMO_BY_TYPE(g_player, a.type);
        if (cur != a.total) WEAPON::SET_PED_AMMO_BY_TYPE(g_player, a.type, a.total, 0);
    }
    Hash held = WEAPON::_GET_PED_CURRENT_HELD_WEAPON(g_player);
    if (then.weapon != 0 && then.weapon != held && WEAPON::HAS_PED_GOT_WEAPON(g_player, then.weapon, 0, FALSE)) {
        WEAPON::SET_CURRENT_PED_WEAPON(g_player, then.weapon, TRUE, 0, FALSE, FALSE, 0);
        held = then.weapon;
    }
    if (then.clip >= 0 && then.hasGuid && then.weapon != 0 && then.weapon == held) {
        int curClip = -1;
        uint32_t guidCopy[4];
        memcpy(guidCopy, then.guid, 16);
        if (WEAPON::_GET_AMMO_IN_CLIP_BY_INVENTORY_UID(g_player, reinterpret_cast<Any>(&curClip), reinterpret_cast<Any>(guidCopy)) && curClip != then.clip)
            setWeaponClipByGuid(g_player, then.guid, then.clip);
    }
}

void readDamage(Entity e, State& s) {
    s.engine = VEHICLE::GET_VEHICLE_ENGINE_HEALTH(e);
    s.body = VEHICLE::GET_VEHICLE_BODY_HEALTH(e);
    s.tank = VEHICLE::GET_VEHICLE_PETROL_TANK_HEALTH(e);
    s.fuel = world::fuel(e);
    s.dirt = VEHICLE::GET_VEHICLE_DIRT_LEVEL(e);
    s.brokenParts = static_cast<uint16_t>(std::max(0, VEHICLE::GET_VEHICLE_NUM_OF_BROKEN_OFF_PARTS(e)));
    s.loosenParts = VEHICLE::GET_VEHICLE_NUM_OF_BROKEN_LOOSEN_PARTS(e);
    for (int i = 0; i < kSwitches; i++) s.switches[i] = kSwitch[i].read(e);
    s.tyres = s.doors = s.windows = 0;
    for (int i = 0; i < kTyres; i++) s.tyres |= (VEHICLE::IS_VEHICLE_TYRE_BURST(e, i, FALSE) ? 1 : 0) << i;
    for (int i = 0; i < kDoors; i++) s.doors |= (VEHICLE::_IS_VEHICLE_DOOR_BROKEN(e, i) ? 1 : 0) << i;
    for (int i = 0; i < kWindows; i++) s.windows |= (VEHICLE::IS_VEHICLE_WINDOW_INTACT(e, i) ? 0 : 1) << i;
}

// A thing without parts of its own (a bench) breaks another way: the game hides it and puts broken pieces in its place.
uint16_t readObjectBroken(Entity e) {
    const int n = world::objectBrokenCount(e);
    return static_cast<uint16_t>((n >= 0 ? n : OBJECT::HAS_OBJECT_BEEN_BROKEN(e, FALSE) != 0) + !ENTITY::IS_ENTITY_VISIBLE(e));
}

void mendObject(Entity e) {
    OBJECT::FIX_OBJECT_FRAGMENT(e);
    world::resetObjectSkeleton(e);
    if (ENTITY::IS_ENTITY_VISIBLE(e)) return;
    world::showBroken(e);
    ENTITY::SET_ENTITY_COLLISION(e, TRUE, FALSE, FALSE);
}

State read(Entity e, int kind, float dSq) {
    const bool isVehicle = kind == VH_WORLD_VEHICLES;
    const State* before = g_timeline.last(e);
    State s;
    s.t = g_clock;
    s.isVehicle = isVehicle;
    s.pos = ENTITY::GET_ENTITY_COORDS(e, TRUE);
    s.rot = ENTITY::GET_ENTITY_ROTATION(e, 2);
    s.dead = ENTITY::IS_ENTITY_DEAD(e);
    s.health = ENTITY::GET_ENTITY_HEALTH(e);
    s.isObject = kind == VH_WORLD_OBJECTS;
    if (s.isObject) {
        s.brokenParts = readObjectBroken(e), s.groups = world::objectGroups(e);
        if (dSq <= kPoseRadius * kPoseRadius) s.pose = poses::read(e);
        return s;
    }
    if (dSq <= kPoseRadius * kPoseRadius) s.pose = poses::read(e);
    if (isVehicle) {
        if (const float* speed = world::railSpeed(e)) s.rails = true, s.railSpeed = *speed;
        for (int i = 0; i < kDoors; i++) s.door[i] = VEHICLE::GET_VEHICLE_DOOR_ANGLE_RATIO(e, i);
        if (dSq <= kMidRadius * kMidRadius) s.wheelCount = static_cast<uint8_t>(world::readWheels(e, s.wheels, 8));
        const float body = VEHICLE::GET_VEHICLE_BODY_HEALTH(e);
        const uint16_t broken = static_cast<uint16_t>(std::max(0, VEHICLE::GET_VEHICLE_NUM_OF_BROKEN_OFF_PARTS(e)));
        const float loosen = VEHICLE::GET_VEHICLE_NUM_OF_BROKEN_LOOSEN_PARTS(e);
        if (before && before->body == body && before->brokenParts == broken && std::fabs(before->loosenParts - loosen) < 0.01f &&
            before->dead == s.dead && std::floor(before->t / kDamageSeconds) == std::floor(s.t / kDamageSeconds)) {
            s.engine = before->engine, s.body = before->body, s.tank = before->tank, s.dirt = before->dirt, s.fuel = before->fuel;
            s.brokenParts = before->brokenParts, s.loosenParts = before->loosenParts;
            s.tyres = before->tyres, s.doors = before->doors, s.windows = before->windows;
            std::copy_n(before->switches, kSwitches, s.switches);
        } else readDamage(e, s);
        return s;
    }
    s.bird = ENTITY::_GET_IS_BIRD(e) != 0;
    s.flying = s.bird && !s.dead && ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(e, FALSE) > 0.7f;
    if (e != g_player && !s.dead) {
        s.doing = tasks::read(e, before ? &before->doing : nullptr, dSq <= kMidRadius * kMidRadius);
        // Dragged out of a car, and until that reaction is over: the one who drags lets go before the one who falls is done.
        s.jacked = PED::IS_PED_BEING_JACKED(e) || (before && before->jacked && s.doing.slot >= 0 && s.doing.slot < 3 && tasks::same(before->doing, s.doing));
    }
    if (e == g_player) {
        s.parachute = static_cast<int8_t>(PED::GET_PED_PARACHUTE_STATE(e));
        s.freeFall = PED::IS_PED_IN_PARACHUTE_FREE_FALL(e) != 0;
    }
    if (g_falls.last(e)) {
        s.down = true, s.lying = s.pos;
    } else if (!s.flying && !s.freeFall && s.parachute < 0 && (s.down = PED::IS_PED_RAGDOLL(e))) {
        s.lying = s.pos;
        // One heading for the whole fall: a body on its nose has none of its own.
        standUp(s, before ? before->rot.z : s.rot.z, std::clamp(kStanding - ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(e, FALSE), 0.0f, kStanding));
    }
    const Vehicle vehicle = PED::GET_VEHICLE_PED_IS_USING(e, FALSE);
    if (!seated(e, vehicle)) return s;
    if (before && before->vehicle == vehicle && VEHICLE::GET_PED_IN_VEHICLE_SEAT(vehicle, before->seat) == e) {
        s.vehicle = vehicle, s.seat = before->seat;
        return s;
    }
    for (int seat = -1; seat < 8; seat++) {
        if (VEHICLE::GET_PED_IN_VEHICLE_SEAT(vehicle, seat) != e) continue;
        s.vehicle = vehicle;
        s.seat = seat;
        break;
    }
    return s;
}

void lookAround(const Vector3& here) {
    static world::Near nearBuf[1024];
    static Entity fallbackBuf[1024];
    g_around.clear();
    const float objMaxSq = kRadius * kRadius;
    for (const auto& [e, track] : g_timeline.tracks()) {
        if (!track.back().isObject || track.back().isProjectile) continue;
        const float d2 = distSq(track.back().pos, here);
        if (d2 <= objMaxSq) g_around.push_back({e, VH_WORLD_OBJECTS, d2});
    }
    const float radiusSq = kRadius * kRadius;
    for (const int kind : {VH_WORLD_VEHICLES, VH_WORLD_PEDS}) {
        int count = world::around(kind, here, kRadius, nearBuf, 1024);
        if (count >= 0) {
            for (int i = 0; i < count; i++) {
                const Entity e = nearBuf[i].e;
                if (e == g_player || effect::owns(e)) continue;
                // What hangs on something else goes back with it.
                if (kind == VH_WORLD_VEHICLES && ENTITY::IS_ENTITY_ATTACHED(e) && !world::railSpeed(e)) {
                    g_hung.insert(e);
                    continue;
                }
                g_around.push_back({e, kind, nearBuf[i].distSq});
            }
        } else {
            count = std::min(worldGetAll(kind, fallbackBuf, 1024), 1024);
            for (int i = 0; i < count; i++) {
                const Entity e = fallbackBuf[i];
                if (e == g_player || effect::owns(e)) continue;
                const float d2 = distSq(ENTITY::GET_ENTITY_COORDS(e, TRUE), here);
                if (d2 > radiusSq) continue;
                if (kind == VH_WORLD_VEHICLES && ENTITY::IS_ENTITY_ATTACHED(e) && !world::railSpeed(e)) {
                    g_hung.insert(e);
                    continue;
                }
                g_around.push_back({e, kind, d2});
            }
        }
    }
    std::sort(g_around.begin(), g_around.end(), [](const Around& a, const Around& b) { return a.distSq < b.distSq; });
}

// An object that has just started to move, rotate or break: polled every frame so fast hits keep their upright pose.
void lookForObjects(const Vector3& here) {
    static world::Moved moved[128];
    static double looked = -1;
    const double before = looked;
    looked = g_clock;
    const int count = world::movedObjects(here, kObjectRadius, g_clock, moved, 128);
    for (int i = 0; i < count; i++) {
        const world::Moved& m = moved[i];
        // A broken-off piece whose parent is a static map entity (e.g., CBuilding sign/railing) not in kObjectPool.
        if (m.isFragment && (m.ownerRef & 0x1FFFFu) != 0x1FFFFu && !m.owner.valid()) {
            const bool seen = std::any_of(g_brokenRefs.begin(), g_brokenRefs.end(), [&](const BrokenRef& b) { return b.ref == m.ownerRef; });
            if (!seen && g_brokenRefs.size() < 128) g_brokenRefs.push_back({m.ownerRef, g_clock, false});
        }
        const Entity e = m.e;
        const float d2 = distSq(m.before, here);
        if (const State* last = g_timeline.last(e)) {
            if (g_clock - last->t < kSampleClose) continue;
            // It lay there up to now: without this it would seem to have crept since the last look.
            if (before > last->t && atRest(g_timeline.tracks().at(e))) {
                State still = *last;
                still.t = before;
                g_timeline.add(e, still);
            }
            g_timeline.add(e, read(e, VH_WORLD_OBJECTS, d2));
            continue;
        }
        State s = read(e, VH_WORLD_OBJECTS, d2), still = s;
        still.t = before >= 0 && before < g_clock ? std::max(before, g_clock - 0.5) : g_clock - 0.01;
        still.pos = m.before;
        still.rot = m.beforeRot;
        still.pose = nullptr;  // never copy a post-impact bent skeleton into the pre-impact still state
        still.since = true;
        still.brokenParts = m.broken, still.groups = m.groups;
        still.isFragment = m.isFragment;
        still.owner = m.owner;
        if (m.mount.on.valid()) still.mount = m.mount;
        else if (m.isFragment) still.t = std::min(m.born >= 0 ? m.born : g_clock, s.t - 0.01), still.born = true;
        // Come with the street a while ago, it did not come from this hit: it stood there, up to now.
        else if (m.born >= 0 && g_clock - m.born <= kGone) still.t = std::min(m.born, s.t - 0.01), still.born = true;
        g_timeline.add(e, still);
        g_timeline.add(e, s);
        g_around.insert(g_around.begin(), {e, VH_WORLD_OBJECTS, d2});
    }
    g_brokenRefs.erase(std::remove_if(g_brokenRefs.begin(), g_brokenRefs.end(),
                                      [](const BrokenRef& b) { return b.t < g_clock - kHistorySeconds - 1; }),
                       g_brokenRefs.end());
}

// Track live projectiles (grenades, molotovs, sticky bombs, rockets) every frame from the moment they launch.
void recordProjectiles(const Vector3& here) {
    static Entity projBuf[32];
    const int count = world::projectiles(here, kRadius, projBuf, 32);
    for (int i = 0; i < count; i++) {
        const Entity e = projBuf[i];
        if (!ENTITY::DOES_ENTITY_EXIST(e)) continue;
        const State* before = g_timeline.last(e);
        State s = read(e, VH_WORLD_OBJECTS, kPoseRadius * kPoseRadius + 1.0f);
        s.isProjectile = true;
        s.modelKey = before && before->modelKey ? before->modelKey : entityModelKey(e);
        g_timeline.add(e, std::move(s));
    }
}

void recordBullets(const Vector3& here) {
    static world::BulletSeg segBuf[64];
    const int count = world::bullets(here, 120.0f, segBuf, 64);
    for (int i = 0; i < count; i++) {
        const world::BulletSeg& seg = segBuf[i];
        bool merged = false;
        for (auto it = g_bullets.rbegin(); it != g_bullets.rend(); ++it) {
            if (g_clock - it->tEnd > 0.15) break;
            if (it->key == seg.key && distance(it->end, seg.start) < 35.0f) {
                it->end = seg.end;
                it->tEnd = g_clock;
                merged = true;
                break;
            }
        }
        if (!merged) g_bullets.push_back({seg.key, g_clock, g_clock, seg.start, seg.end, false});
    }
    while (g_bullets.size() > 512 || (!g_bullets.empty() && g_bullets.front().tEnd < g_clock - kHistorySeconds - 0.5))
        g_bullets.pop_front();
}

Shot screenNow() { return {g_clock, CAM::GET_FINAL_RENDERED_CAM_COORD(), CAM::GET_FINAL_RENDERED_CAM_ROT(2), CAM::GET_FINAL_RENDERED_CAM_FOV()}; }

void record() {
    static double looked = -1;
    static size_t farTurn = 0;
    const double start = now();
    const State me = read(g_player, VH_WORLD_PEDS, 0.0f);
    const State* before = g_timeline.last(g_player);
    if (before && distance(before->pos, me.pos) > 100.0f) g_timeline.clear(), g_shots.clear(), g_brokenRefs.clear(), g_loadout.clear(), g_bullets.clear(), particles::clear(), audio::clear(), stats::clear();  // teleported
    g_timeline.add(g_player, me);
    // Its wheels turn too fast for 20 looks a second.
    if (me.vehicle.valid() && ENTITY::DOES_ENTITY_EXIST(me.vehicle)) g_timeline.add(me.vehicle, read(me.vehicle, VH_WORLD_VEHICLES, 0.0f));
    while (!g_shots.empty() && (g_shots.back().t >= g_clock || g_shots.front().t < g_clock - kHistorySeconds - 0.5))  // undone, or too old
        if (g_shots.back().t >= g_clock) g_shots.pop_back(); else g_shots.pop_front();
    g_shots.push_back(screenNow());
    uint32_t effects[32];
    for (int i = world::screenEffects(effects, 32); i-- > 0;) see(g_effects, effects[i], g_clock);
    if (GRAPHICS::GET_TIMECYCLE_MODIFIER_INDEX() >= 0) see(g_effects, kTint, g_clock);
    g_effects.erase(std::remove_if(g_effects.begin(), g_effects.end(), [](const Seen& e) { return e.to < g_clock - kHistorySeconds - 0.5; }), g_effects.end());
    recordLoadout();
    stats::recordWorld(g_clock);
    recordProjectiles(me.pos);
    recordBullets(me.pos);
    if (looked > g_clock || g_clock - looked >= kListSeconds || g_around.empty()) {
        looked = g_clock;
        lookAround(me.pos);
        g_timeline.trim(g_clock);
    }
    if (g_moments.empty() || g_clock - g_moments.back().t >= kPoliceSeconds) {
        g_moments.push_back({g_clock, CLOCK::GET_CLOCK_HOURS(), CLOCK::GET_CLOCK_MINUTES(), CLOCK::GET_CLOCK_SECONDS(), police::read(g_player), clothes::read(g_player, g_clock)});
        while (g_moments.front().t < g_clock - kHistorySeconds - 1) g_moments.pop_front();
    }
    lookForObjects(me.pos);
    // Pass 0: tracked objects are very cheap to sample; update them first, on a budget of their own, so dense crowds never starve moved/broken props.
    const double objects = now();
    for (const Around& a : g_around) {
        if (a.kind != VH_WORLD_OBJECTS) continue;
        if ((now() - objects) * 1000 >= kBudgetMs) break;
        const auto track = g_timeline.tracks().find(a.e);
        if (track != g_timeline.tracks().end() && g_clock - track->second.back().t < (atRest(track->second) ? kSampleRest : kSampleClose)) continue;
        if (!ENTITY::DOES_ENTITY_EXIST(a.e)) continue;
        g_timeline.add(a.e, read(a.e, a.kind, a.distSq));
    }
    // Pass 1: always keep close entities (<= 45 m) at full 20 Hz. On their own time: what objects take must not be theirs.
    const double living = now();
    const float closeSq = kCloseRadius * kCloseRadius;
    size_t closeEnd = 0;
    for (; closeEnd < g_around.size() && g_around[closeEnd].distSq <= closeSq; closeEnd++) {
        if ((now() - living) * 1000 >= kBudgetMs) break;
        const Around& a = g_around[closeEnd];
        if (a.kind == VH_WORLD_OBJECTS) continue;
        const State* last = g_timeline.last(a.e);
        if ((last && g_clock - last->t < kSampleClose) || !ENTITY::DOES_ENTITY_EXIST(a.e)) continue;
        g_timeline.add(a.e, read(a.e, a.kind, a.distSq));
    }
    // Pass 2: spend remaining budget round-robin on medium and distant entities at lower frequency.
    const size_t rest = g_around.size() > closeEnd ? g_around.size() - closeEnd : 0;
    const double farMs = std::max(kBudgetMs - (now() - living) * 1000, kFarBudgetMs), farStart = now();
    for (size_t i = 0; i < rest && (now() - farStart) * 1000 < farMs; i++) {
        const Around& a = g_around[closeEnd + (farTurn++ % rest)];
        if (a.kind == VH_WORLD_OBJECTS) continue;
        const State* last = g_timeline.last(a.e);
        if ((last && g_clock - last->t < sampleInterval(a)) || !ENTITY::DOES_ENTITY_EXIST(a.e)) continue;
        g_timeline.add(a.e, read(a.e, a.kind, a.distSq));
    }
    const double ms = (now() - start) * 1000;
    g_sampleMs = g_sampleMs * 0.95 + ms * 0.05;
    g_worstMs = std::max(g_worstMs, ms);
}

double oldest() {
    const auto it = g_timeline.tracks().find(g_player);
    return it == g_timeline.tracks().end() ? g_clock : it->second.front().t;
}

// ---- Rewinding ----

void freeze(const Entity& e, Live& live, bool on) {
    if (live.frozen == on) return;
    ENTITY::FREEZE_ENTITY_POSITION(e, on);
    live.frozen = on;
}

void setTransform(const Entity& e, const Vector3& pos, const Vector3& rot, Live& live, bool allowSkip) {
    if (allowSkip && live.frozen && samePoseTransform(live, pos, rot)) return;
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(e, pos, FALSE, FALSE, FALSE, 0.0f);
    ENTITY::SET_ENTITY_ROTATION(e, rot, 2, TRUE);
    live.lastPos = pos;
    live.lastRot = rot;
    live.hasApplied = true;
}

void setRailSpeed(const Entity& e, float speed) {
    if (float* v = world::railSpeed(e)) v[0] = v[1] = v[3] = v[4] = speed;  // as SET_TRAIN_SPEED does, which has a limit
}

// The game puts a train on its track itself, from its speed: so it gets the speed that brings it where it was.
void applyTrain(const Entity& e, const State& s) {
    const float dt = MISC::GET_FRAME_TIME();
    if (dt <= 0) return;
    const Vector3 here = ENTITY::GET_ENTITY_COORDS(e, TRUE), ahead = ENTITY::GET_ENTITY_FORWARD_VECTOR(e);
    const float along = (s.pos.x - here.x) * ahead.x + (s.pos.y - here.y) * ahead.y + (s.pos.z - here.z) * ahead.z;
    // Speed counts along the track, which a carriage may face either way.
    const float facing = (s.vel.x * ahead.x + s.vel.y * ahead.y + s.vel.z * ahead.z) * s.railSpeed < 0 ? -1.0f : 1.0f;
    setRailSpeed(e, std::clamp(along * facing / dt, -kRailLimit, kRailLimit));
}

// A door still on its hinges, to where it was. Nothing to do: FALSE.
int putDoors(Entity e, const State& s, const float* before) {
    int moved = 0;
    for (int i = 0; i < kDoors; i++) {
        if (s.doors >> i & 1 || (before && before[i] < kDoorMoved && s.door[i] < kDoorMoved)) continue;
        if (std::fabs(VEHICLE::GET_VEHICLE_DOOR_ANGLE_RATIO(e, i) - s.door[i]) < kDoorMoved) continue;
        if (s.door[i] < kDoorMoved) VEHICLE::SET_VEHICLE_DOOR_SHUT(e, i, TRUE);
        else VEHICLE::SET_VEHICLE_DOOR_CONTROL(e, i, 0, s.door[i]);  // 0: off its latch first
        moved++;
    }
    return moved;
}

void applyVehicle(Entity e, const State& s, Live& live, const Timeline::Track& track) {
    const State current = live.damage;
    State dented = current;
    dented.body = live.dents;
    Repair repair = repairFor(s, current);
    // The game takes all dents out at once: at the hit that made them, not at a bumper that came loose afterwards.
    if (const Repair all = repairFor(s, dented); all.whole && (current.dead || !harderBefore(track, s, live.dents))) {
        repair = all;
    } else if (repair.whole) {
        repair = {};
        repair.any = true;
        repair.fixTyres = current.tyres & ~s.tyres;
    }
    // An engine that burned down slowly comes back in many small steps: those don't count.
    if (repair.any && (!repair.whole || live.fixTries++ < kTries)) {
        live.repaired = true;
        if (repair.whole) {
            if (FIRE::IS_ENTITY_ON_FIRE(e)) FIRE::STOP_ENTITY_FIRE(e, FALSE, FALSE);
            VEHICLE::SET_VEHICLE_FIXED(e);
            g_whole.insert(e);
            if (world::hasDriveable(e)) VEHICLE::SET_VEHICLE_UNDRIVEABLE(e, FALSE);
            for (int i = 0; i < kTyres; i++) if (repair.burstTyres >> i & 1) VEHICLE::SET_VEHICLE_TYRE_BURST(e, i, FALSE, 1000.0f);
            for (int i = 0; i < kDoors; i++) if (repair.dropDoors >> i & 1) VEHICLE::SET_VEHICLE_DOOR_BROKEN(e, i, TRUE);
            for (int i = 0; i < kWindows; i++) if (repair.dropWindows >> i & 1) VEHICLE::REMOVE_VEHICLE_WINDOW(e, i);
            VEHICLE::SET_VEHICLE_DIRT_LEVEL(e, s.dirt);
        }
        for (int i = 0; i < kTyres; i++) if (repair.fixTyres >> i & 1) VEHICLE::SET_VEHICLE_TYRE_FIXED(e, i);
        ENTITY::SET_ENTITY_HEALTH(e, s.health, Entity{}, FALSE, FALSE);
        VEHICLE::SET_VEHICLE_ENGINE_HEALTH(e, s.engine);
        VEHICLE::SET_VEHICLE_BODY_HEALTH(e, s.body);
        VEHICLE::SET_VEHICLE_PETROL_TANK_HEALTH(e, s.tank);
        char line[128];
        if (repair.whole) snprintf(line, sizeof(line), "Rewind: vehicle repaired, body %.2f -> %.2f", current.body, s.body), logLine(line);
        // Update tracked damage directly: SET_VEHICLE_FIXED can take a frame to reflect in getters, which used to retrigger repairs.
        live.damage.dead = s.dead;
        live.damage.body = std::max(live.damage.body, s.body);
        live.damage.engine = std::max(live.damage.engine, s.engine);
        live.damage.tank = std::max(live.damage.tank, s.tank);
        live.damage.tyres &= s.tyres;
        if (repair.whole) {
            live.dents = s.body;
            live.damage.dirt = s.dirt;
            live.damage.doors = s.doors;
            live.damage.windows = s.windows;
            live.damage.brokenParts = s.brokenParts;
            live.damage.loosenParts = s.loosenParts;
        }
    }
    for (int i = 0; i < kSwitches; i++) {
        if (live.damage.switches[i] == s.switches[i]) continue;
        if (i == 0 && s.switches[0]) world::mendEngine(e, s.fuel);
        kSwitch[i].write(e, s.switches[i]);
        live.damage.switches[i] = s.switches[i];
    }
    putDoors(e, s, live.damage.door);
    std::copy_n(s.door, kDoors, live.damage.door);
    if (s.rails) return applyTrain(e, s);
    freeze(e, live, true);
    if (s.wheelCount > 0) world::writeWheels(e, s.wheels, s.wheelCount, false);
    if (s.pose) poses::applyDirect(e, s.pose);
    setTransform(e, s.pos, s.rot, live, true);
}

void heal(Entity e, int health) {
    if (ENTITY::GET_ENTITY_HEALTH(e) < health) PED::CLEAR_PED_BLOOD_DAMAGE(e);
    ENTITY::SET_ENTITY_HEALTH(e, health, Entity{}, FALSE, FALSE);
}

// The player looks around freely in a rewind, until it puts them in or out of a vehicle: the game's camera then travels to its
// new place, through the inside of the car, and crawls as the world is slowed. From there on the screen shows what it showed then.
void showView(double cursor, const Entity& seat) {
    if (g_shots.empty()) return;
    if (g_viewSince < 0) {
        if (seat == g_seatNow || !CAM::IS_GAMEPLAY_CAM_RENDERING()) return;  // a mission's own camera stays
        g_viewFrom = screenNow();
        if (g_cam < 0 || !CAM::DOES_CAM_EXIST(g_cam)) g_cam = CAM::CREATE_CAMERA_WITH_PARAMS(kScriptCam, g_viewFrom.pos, g_viewFrom.rot, g_viewFrom.fov, TRUE, 2);
        if (!CAM::DOES_CAM_EXIST(g_cam)) return;
        CAM::SET_CAM_ACTIVE(g_cam, TRUE);
        CAM::RENDER_SCRIPT_CAMS(TRUE, FALSE, 0, TRUE, FALSE, 0);
        g_viewSince = now();
    }
    const float f = static_cast<float>(std::min((now() - g_viewSince) / kViewBlend, 1.0));
    const Shot shot = mix(g_viewFrom, shotAt(g_shots, cursor), f * f * (3 - 2 * f));
    CAM::SET_CAM_COORD(g_cam, shot.pos, FALSE);
    CAM::SET_CAM_ROT(g_cam, shot.rot, 2, FALSE);
    CAM::SET_CAM_FOV(g_cam, shot.fov);
}

// Whatever is on the screen and was not then goes: a flash, a blur or a tint leaves where it came.
void undoEffects(double cursor) {
    static double done = 0;
    if (now() - done < 0.1) return;  // the game takes a moment to end one
    done = now();
    uint32_t effects[32];
    for (int i = world::screenEffects(effects, 32); i-- > 0;)
        if (!wasThere(g_effects, effects[i], cursor)) GRAPHICS::_ANIMPOSTFX_STOP_STACKHASH_POSTFX(effects[i]), g_effectsUndone++;
    if (GRAPHICS::GET_TIMECYCLE_MODIFIER_INDEX() >= 0 && !wasThere(g_effects, kTint, cursor)) GRAPHICS::CLEAR_TIMECYCLE_MODIFIER(), g_effectsUndone++;
}

void giveViewBack() {
    if (g_viewSince < 0) return;
    g_viewSince = -1;
    CAM::RENDER_SCRIPT_CAMS(FALSE, TRUE, kViewBackMs, TRUE, FALSE, 0);
}

void applyPed(Entity e, const State& s, Live& live) {
    // The screen reddens with the player's health: that of then, all along.
    if (e == g_player && !s.dead && ENTITY::GET_ENTITY_HEALTH(e) != s.health) heal(e, s.health);
    if (!s.dead && e != g_player && ENTITY::IS_ENTITY_DEAD(e) && live.reviveTries++ < kTries) {
        GRAPHICS::REMOVE_DECALS_IN_RANGE(ENTITY::GET_ENTITY_COORDS(e, TRUE), kBlood);
        // The game stands them up where they are: first where they stood.
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(e, s.pos, FALSE, FALSE, FALSE, 0.0f);
        ENTITY::SET_ENTITY_ROTATION(e, s.rot, 2, TRUE);
        PED::RESURRECT_PED(e);
        PED::REVIVE_INJURED_PED(e);
        ENTITY::SET_ENTITY_HEALTH(e, s.health, Entity{}, FALSE, FALSE);
        PED::CLEAR_PED_BLOOD_DAMAGE(e);
        TASK::CLEAR_PED_TASKS_IMMEDIATELY(e, FALSE, FALSE);
        live.revived = true;
        live.hasApplied = false;
    }
    if (s.vehicle.valid() && ENTITY::DOES_ENTITY_EXIST(s.vehicle)) {
        if (!seated(e, s.vehicle) && live.seatTries++ < kTries) {
            freeze(e, live, false);
            PED::SET_PED_INTO_VEHICLE(e, s.vehicle, s.seat);
            live.hasApplied = false;
        }
        return;  // the vehicle carries them
    }
    if (PED::IS_PED_IN_ANY_VEHICLE(e, FALSE, FALSE, FALSE) && live.seatTries++ < kTries) {
        // This one takes a ped out of a vehicle. It wants the place under the feet, about a metre lower.
        ENTITY::SET_ENTITY_COORDS(e, Vector3{s.pos.x, s.pos.y, s.pos.z - 1.0f}, FALSE, FALSE, FALSE, FALSE, -1.0f);
        live.hasApplied = false;
        return;
    }
    // Only once back before the fall: let go earlier, the body is still limp and goes on falling.
    // Never clear tasks on an airborne bird or parachuting ped: doing so kills flight / canopy control.
    if (!s.dead && !s.down && !s.flying && !s.freeFall && s.parachute < 0 && PED::IS_PED_RAGDOLL(e)) {
        TASK::CLEAR_PED_TASKS_IMMEDIATELY(e, FALSE, FALSE);
        live.hasApplied = false;
    }
    freeze(e, live, true);
    setTransform(e, s.pos, s.rot, live, false);
}

// Is a piece of OWNER still flying at CURSOR? Whole again, it would lose it in the air.
bool pieceOut(const Entity& owner, double cursor) {
    return std::any_of(g_active.begin(), g_active.end(), [&](const Active& p) { return p.live.debris && !p.live.gone && p.live.owner == owner && p.track->front().t < cursor; });
}

void applyObject(Entity e, const State& s, Live& live, const Timeline::Track& track, double cursor) {
    if (ENTITY::IS_ENTITY_ATTACHED(e)) return;  // somebody picked it up
    if (live.hidden) {
        ENTITY::SET_ENTITY_VISIBLE(e, TRUE);
        live.hidden = false;
    }
    if ((live.damage.brokenParts > s.brokenParts || lostGroups(s.groups, live.damage.groups)) && !live.debris && !wholerBefore(track, s) && !pieceOut(e, cursor)) {
        mendObject(e);
        live.damage.brokenParts = s.brokenParts, live.damage.groups = s.groups;
        live.repaired = true;
        live.hasApplied = false;
        g_whole.insert(e);  // its pieces go
    }
    freeze(e, live, true);
    if (live.hasApplied) g_worstJump = std::max(g_worstJump, distance(live.lastPos, s.pos));
    setTransform(e, s.pos, s.rot, live, !live.isProjectile);
    if (s.pose) poses::applyDirect(e, s.pose);  // frozen, the game does not animate it: a sign would stay bent, then jump
}

// Back on what it hung on (truck bed, ped's hand, prop), which carries it from here on.
void remount(const Active& a, Live& live) {
    const Mount& m = a.track->front().mount;
    if (!ENTITY::DOES_ENTITY_EXIST(m.on)) return;
    freeze(a.e, live, false);
    ENTITY::ATTACH_ENTITY_TO_ENTITY(a.e, m.on, m.bone, m.pos, m.rot, FALSE, FALSE, TRUE, FALSE, 2);
    live.mounted = true;
}

// Some cars take no speed in the very frame they are thawed.
void pushOn() {
    if (g_push.empty()) return;
    for (const Push& p : g_push)
        if (ENTITY::DOES_ENTITY_EXIST(p.e) && ENTITY::GET_ENTITY_SPEED(p.e) < 0.5f * std::hypot(p.vel.x, p.vel.y)) ENTITY::SET_ENTITY_VELOCITY(p.e, p.vel);
    if (g_clock >= g_pushUntil) g_push.clear();
}

// The crash that was undone can still stall an engine in the frames after: the game counts the damage later.
void startEngines() {
    if (g_starts.empty()) return;
    for (Start& s : g_starts) {
        if (g_clock < s.again || !ENTITY::DOES_ENTITY_EXIST(s.e) || ENTITY::IS_ENTITY_DEAD(s.e) || world::engineOn(s.e)) continue;
        s.again = g_clock + 0.2;  // time for the starter
        g_noStart |= world::mendEngine(s.e, s.fuel);
        VEHICLE::SET_VEHICLE_ENGINE_ON(s.e, TRUE, TRUE, FALSE);
    }
    if (g_clock < g_startUntil) return;
    int stalled = 0;
    for (const Start& s : g_starts) stalled += ENTITY::DOES_ENTITY_EXIST(s.e) && !world::engineOn(s.e);
    char line[128];
    snprintf(line, sizeof(line), "Rewind: %zu engines looked after (reasons not to start lifted %x), %d still stalled", g_starts.size(), g_noStart, stalled);
    g_noStart = 0;
    logLine(line);
    g_starts.clear();
}

const Moment* momentAt(double cursor) {
    for (auto it = g_moments.rbegin(); it != g_moments.rend(); ++it) if (it->t <= cursor) return &*it;
    return g_moments.empty() ? nullptr : &g_moments.front();
}

// A few times a second: the game writes in its records too, and needs a moment for new ones.
void goPolice(const std::shared_ptr<const police::Known>& then) {
    static double done = 0;
    if (!then || now() - done < kPoliceStep) return;
    done = now();
    police::goTo(g_player, *then);
}

// A crime somebody saw is reported a while later, stars or not: undone, it would still bring the police. The game forgets it
// while no star is allowed (found for Kerosene, player.cpp).
void calm() {
    if (g_starCap >= 0) return;
    const int cap = PLAYER::GET_MAX_WANTED_LEVEL();
    if (cap <= 0) return;  // another mod keeps the police away
    g_starCap = cap;
    g_calmUntil = g_clock + kCalm;
    PLAYER::SET_MAX_WANTED_LEVEL(0);
    PLAYER::_SET_DISABLE_PLAYER_WANTED_LEVEL(g_player, TRUE);
}

void endCalm() {
    if (g_starCap < 0) return;
    PLAYER::_SET_DISABLE_PLAYER_WANTED_LEVEL(g_player, FALSE);
    PLAYER::SET_MAX_WANTED_LEVEL(g_starCap);
    g_starCap = -1;
}

void watchPolice() {
    if (g_starCap >= 0) {
        if (g_clock < g_calmUntil) PLAYER::CLEAR_PLAYER_WANTED_LEVEL(g_player);
        else endCalm();
    }
    if (g_clock >= g_watchUntil) return;
    const int stars = PLAYER::GET_PLAYER_WANTED_LEVEL(g_player);
    if (stars == 0) return;
    g_watchUntil = 0;
    char line[96];
    snprintf(line, sizeof(line), "Rewind: %d stars came %.1f s after letting go without any", stars, g_clock - g_letGoAt);
    logLine(line);
}

// More than once: a fire going out still blackens the ground after the explosion's own mark is gone.
void wipeMarks() {
    static double done = 0;
    if (now() - done < kWipeStep) return;
    done = now();
    for (const Vector3& at : g_putOut) GRAPHICS::REMOVE_DECALS_IN_RANGE(at, kScorch);
    if (g_rewinding) g_marksUndone += world::undoMarks(g_cursor), g_burnsUndone += world::undoBurns(g_cursor);
    else world::undoBurns(g_wipeUntil - kWipe, &g_putOut, kScorch);
}

void drawBulletsAndGhosts(double cursor) {
    // Reversed bullets: clear the bullet hole decal on impact, then draw a bright tracer zipping back into the gun barrel.
    // Note: ViceHook's drawLine width is a fraction of window height (e.g. 0.002 ~= 2 px at 1080p), NOT pixels.
    for (BulletTrack& b : g_bullets) {
        const double dur = std::clamp(b.tEnd - b.tStart, 0.22, 0.42);
        if (cursor <= b.tEnd && !b.decalCleared) {
            GRAPHICS::REMOVE_DECALS_IN_RANGE(b.end, 0.45f);
            b.decalCleared = true;
        }
        if (cursor > b.tEnd || cursor < b.tEnd - dur) continue;
        const float p = static_cast<float>((b.tEnd - cursor) / dur);  // 0 at impact -> 1 back at muzzle
        const Vector3 head = lerp3(b.end, b.start, p);
        const Vector3 tail = lerp3(b.end, b.start, std::max(0.0f, p - 0.28f));
        float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
        if (!worldToScreen(tail, &x1, &y1) || !worldToScreen(head, &x2, &y2)) continue;
        drawLine(x1, y1, x2, y2, 0.0040f, 0xFFAE3390);
        drawLine(x1, y1, x2, y2, 0.0018f, 0xFFF5CCFF);
        drawRect(x2 - 0.0018f, y2 - 0.0028f, 0.0036f, 0.0056f, 0xFFFFFFFF);
        g_bulletsDrawn++;
    }
    // Reversed exploded projectiles: fly the respawned 3D grenade/molotov/rocket back along its exact arc into hand/gun.
    for (GhostProj& g : g_ghosts) {
        const double tFirst = g.track->front().t, tLast = g.track->back().t;
        const double span = tLast - tFirst;
        const double tMin = span < 0.15 ? tLast - 0.15 : tFirst;
        const bool inFlight = cursor >= tMin && cursor <= tLast;
        const std::optional<State> s = inFlight ? Timeline::at(*g.track, std::clamp(cursor, tFirst, tLast)) : std::nullopt;
        if (!s) {
            if (g.obj.valid() && g.visible && ENTITY::DOES_ENTITY_EXIST(g.obj)) {
                ENTITY::SET_ENTITY_VISIBLE(g.obj, FALSE);
                g.visible = false;
            }
            continue;
        }
        if (g.obj.valid() && ENTITY::DOES_ENTITY_EXIST(g.obj)) {
            if (!g.visible) {
                ENTITY::SET_ENTITY_VISIBLE(g.obj, TRUE);
                g.visible = true;
            }
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(g.obj, s->pos, FALSE, FALSE, FALSE, 0.0f);
            ENTITY::SET_ENTITY_ROTATION(g.obj, s->rot, 2, TRUE);
        } else {
            // Fallback marker only if the 3D prop failed to spawn.
            float x2 = 0, y2 = 0;
            if (worldToScreen(s->pos, &x2, &y2)) drawRect(x2 - 0.003f, y2 - 0.005f, 0.006f, 0.010f, 0xFFDD88FF);
        }
    }
}

// The fires an undone explosion left would burn the repaired cars again. The game keeps them going meanwhile: put out
// here, and once more on release.
void putOut(const Vector3& at) {
    FIRE::STOP_FIRE_IN_RANGE(at, kFire);
    for (const Vector3& p : g_putOut) if (distance(p, at) < 1.0f) return;
    g_putOut.push_back(at);
}

// A projectile before its launch, a piece of a car or object that has it again.
bool unborn(const Active& a, double cursor) {
    if (a.live.debris && a.live.owner.valid() && g_whole.count(a.live.owner)) return true;
    return (a.live.isProjectile || a.live.debris) && cursor < a.track->front().t;
}

// Traffic comes into the world at the same few places: back before a car came, another one may be driving through it.
bool spotTaken(const Active& a, double cursor) {
    if (!a.live.isVehicle || !a.live.hasApplied || a.track->front().t - cursor < kNotYet || g_hung.count(a.e)) return false;
    for (const Active& b : g_active) {
        if (!b.live.isVehicle) break;  // vehicles come first
        if (&b != &a && b.live.hasApplied && distance(a.live.lastPos, b.live.lastPos) < kSameSpot && Timeline::at(*b.track, cursor))
            return !ENTITY::IS_ENTITY_A_MISSION_ENTITY(a.e) && !seated(g_player, a.e);
    }
    return false;
}

template <class F>
void withRiders(Vehicle car, F each) {
    for (int seat = -1; seat < 8; seat++) {
        const Ped rider = VEHICLE::GET_PED_IN_VEHICLE_SEAT(car, seat);
        if (rider.valid() && rider != g_player) each(rider);
    }
    for (const Entity& e : g_hung) if (ENTITY::DOES_ENTITY_EXIST(e) && ENTITY::GET_ENTITY_ATTACHED_TO(e) == car) each(e);
    each(car);
}

void remove(Entity e) {
    if (!ENTITY::DOES_ENTITY_EXIST(e)) return;
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(e, TRUE, TRUE);  // the game only lets a script delete its own
    ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&e));
}

// For finding faults: with a file Rewind-trace.txt next to the mod, what every object that moved did in a rewind goes into it.
FILE* g_trace = nullptr;
void openTrace() {
    wchar_t path[MAX_PATH];
    if (!GetModuleFileNameW(g_module, path, MAX_PATH)) return;
    std::wstring file(path);
    file = file.substr(0, file.find_last_of(L"\\/") + 1) + L"Rewind-trace.txt";
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES || _wfopen_s(&g_trace, file.c_str(), L"a")) return g_trace = nullptr, void();
    fprintf(g_trace, "REWIND %.3f\n", g_clock);
    for (const Active& a : g_active) {
        const Timeline::Track& t = *a.track;
        if (!a.live.isObject || std::none_of(t.begin(), t.end(), [&](const State& s) { return distance(s.pos, t.front().pos) > 0.3f || s.brokenParts != t.front().brokenParts || s.groups != t.front().groups; })) continue;
        fprintf(g_trace, "OBJECT %llx model %llx debris %d owner %llx born %d mount %d\n", a.e.b, static_cast<unsigned long long>(entityModelKey(a.e)), a.live.debris, a.live.owner.b, t.front().born, t.front().mount.on.valid());
        const State* last = nullptr;
        for (const State& s : t) {
            if (last && s.t - last->t < 0.5 && distance(last->pos, s.pos) < 0.02f && last->brokenParts == s.brokenParts && last->groups == s.groups) continue;
            fprintf(g_trace, " rec %.3f pos %.2f %.2f %.2f rot %.2f %.2f %.2f broken %d groups %d bones %d\n", s.t, s.pos.x, s.pos.y, s.pos.z, s.rot.x, s.rot.y, s.rot.z, s.brokenParts, s.groups, s.pose ? static_cast<int>(s.pose->bones.size()) : -1);
            last = &s;
        }
    }
}
void trace(const Active& a, double cursor, const char* what, const Vector3& p) {
    if (g_trace && a.live.isObject) fprintf(g_trace, " %s %llx %.3f pos %.2f %.2f %.2f seen %d repaired %d\n", what, a.e.b, cursor, p.x, p.y, p.z, ENTITY::IS_ENTITY_VISIBLE(a.e), a.live.repaired);
}

// Its piece is undone, so it is whole again, even if it was too far or too many to be followed itself.
void mendOwner(Entity owner, double cursor) {
    if (!owner.valid() || g_whole.count(owner) || !ENTITY::DOES_ENTITY_EXIST(owner) || ENTITY::IS_ENTITY_A_VEHICLE(owner) || pieceOut(owner, cursor)) return;
    mendObject(owner);
    g_whole.insert(owner);
    g_staticMended++;
    g_staticUnseen += !ENTITY::IS_ENTITY_VISIBLE(owner);
}

void apply(double cursor) {
    const double start = now();
    g_cursor = cursor;
    poses::watch(g_player);
    // g_active is already ordered vehicles first, then objects/projectiles and peds, with only entities alive at startRewind.
    for (Active& a : g_active) {
        if (a.live.gone || a.live.mounted) continue;
        if (a.track->front().mount.on.valid() && cursor <= a.track->front().t && ENTITY::DOES_ENTITY_EXIST(a.e)) {
            remount(a, a.live);
            if (a.live.mounted) continue;
        }
        const std::optional<State> s = unborn(a, cursor) ? std::nullopt : Timeline::at(*a.track, cursor);
        if (!s) {
            // Not launched or torn off yet: hide and freeze it until release (when it is deleted).
            if (unborn(a, cursor)) {
                if (!ENTITY::DOES_ENTITY_EXIST(a.e)) {
                    a.live.gone = true;
                    continue;
                }
                freeze(a.e, a.live, true);
                if (a.live.debris) mendOwner(a.live.owner, cursor);
                if (!a.live.hidden) {
                    trace(a, cursor, "hide", a.live.lastPos);
                    ENTITY::SET_ENTITY_VISIBLE(a.e, FALSE);
                    a.live.hidden = true;
                }
            } else if (!a.live.hidden && spotTaken(a, cursor)) {
                withRiders(a.e, [](Entity e) { ENTITY::SET_ENTITY_VISIBLE(e, FALSE); });
                a.live.hidden = true;
            }
            continue;
        }
        if (!ENTITY::DOES_ENTITY_EXIST(a.e)) {
            a.live.gone = true;
            continue;
        }
        // A limp body that lay there then too: taken in hand it would lose its limpness, and jump when let go.
        if (s->down && !a.live.frozen && PED::IS_PED_RAGDOLL(a.e) && distance(s->lying, ENTITY::GET_ENTITY_COORDS(a.e, TRUE)) < kSamePlace) continue;
        if (a.live.isVehicle) applyVehicle(a.e, *s, a.live, *a.track);
        else if (a.live.isObject) {
            // Where the last frame left it and where it goes now: apart means something else moves it.
            if (g_trace && a.live.hasApplied && distance(a.live.lastPos, s->pos) > 0.3f) trace(a, cursor, "from", ENTITY::GET_ENTITY_COORDS(a.e, TRUE)), trace(a, cursor, "to", s->pos);
            const bool whole = a.live.repaired;
            applyObject(a.e, *s, a.live, *a.track, cursor);
            if (a.live.repaired && !whole) trace(a, cursor, "mend", s->pos);
        }
        else applyPed(a.e, *s, a.live);
        if (a.e == g_player) showView(cursor, s->vehicle);
        if (s->pose) poses::hold(a.e, s->pose, 1);
    }
    for (BrokenRef& br : g_brokenRefs) {
        if (!br.fixed && cursor <= br.t) {
            if (world::fixEntityByRef(br.ref)) g_staticMended++;
            br.fixed = true;
        }
    }
    const std::optional<State> shown = g_timeline.at(g_player, cursor);
    effect::frame(g_player, shown ? &*shown : nullptr, std::min(start - g_effectAt, 0.1));
    g_effectAt = start;
    poses::show();
    applyLoadout(cursor);
    if (const Moment* then = momentAt(cursor)) {
        goPolice(then->police);
        g_clothes = then->clothes;
        if (g_clothes) clothes::goTo(g_player, *g_clothes, now());
    }
    drawBulletsAndGhosts(cursor);
    if (g_smoke) particles::rewindTo(cursor);
    explosions::rewind();
    Vector3 marks[32];
    for (int i = explosions::lit(cursor, marks, 32); i-- > 0;) {
        GRAPHICS::REMOVE_DECALS_IN_RANGE(marks[i], kScorch);
        putOut(marks[i]);
    }
    wipeMarks();
    CAM::STOP_GAMEPLAY_CAM_SHAKING(TRUE);
    undoEffects(cursor);
    EVENT::SUPPRESS_SHOCKING_EVENTS_NEXT_FRAME();  // a world running backwards scares nobody
    const double ms = (now() - start) * 1000;
    g_applyMs = g_applyMs * 0.9 + ms * 0.1;
    g_worstApplyMs = std::max(g_worstApplyMs, ms);
}

// The game can't make a body limp again in the middle of a fall: it would stand up at once. So when a ped is genuinely
// down on the ground (or dead) at release, replay the rest of the fall. If they are still mostly upright mid-stumble,
// leave them live so releasing stops the animation right there instead of forcing a full fall and get-up.
void keepFalls(const std::vector<std::pair<Active*, State>>& there, double cursor) {
    for (const auto& [a, s] : there) {
        const Entity& e = a->e;
        if (!s.down || s.flying || s.freeFall || s.parachute >= 0 || s.vehicle.valid() || !ENTITY::DOES_ENTITY_EXIST(e) || PED::IS_PED_RAGDOLL(e)) continue;
        const float drop = s.pos.z - s.lying.z;
        if (!s.dead && drop < kKeepFallDrop) continue;  // still mostly upright: let live AI resume smoothly here
        State first = s;
        first.t = cursor;
        g_falls.add(e, first);
        double up = 0;
        for (const State& next : *a->track) {
            if (next.t <= cursor) continue;
            if (next.vehicle.valid() || (up > 0 && (next.down || next.t > up + kUpSeconds))) break;
            if (!next.down && up == 0) up = next.t;
            g_falls.add(e, next);
            if (next.dead && distance(next.pos, a->track->back().pos) < kSamePlace) break;  // come to rest
        }
        ENTITY::FREEZE_ENTITY_POSITION(e, TRUE);
    }
}

void playFalls() {
    std::vector<Entity> over;
    for (const auto& [e, track] : g_falls.tracks()) {
        const State& end = track.back();
        const bool there = ENTITY::DOES_ENTITY_EXIST(e);
        const std::optional<State> s = there && g_clock < end.t ? Timeline::at(track, g_clock) : std::nullopt;
        // If the player hits a living ped during the fall hand-off, release them immediately so they aren't stuck on rails.
        const bool interrupted = s && !s->dead && e != g_player && ENTITY::GET_ENTITY_HEALTH(e) < s->health - 2;
        if (!s || interrupted) {
            over.push_back(e);
            if (!there) continue;
            ENTITY::FREEZE_ENTITY_POSITION(e, FALSE);
            const double seconds = interrupted ? kEaseSeconds : (end.down && !end.dead ? kSlowEase : kEaseSeconds);
            const std::shared_ptr<const Pose>& pose = (interrupted && s->pose) ? s->pose : end.pose;
            if (pose) g_easing[e] = {pose, seconds, seconds};
            continue;
        }
        if (s->dead && e != g_player && !ENTITY::IS_ENTITY_DEAD(e)) ENTITY::SET_ENTITY_HEALTH(e, 0, Entity{}, FALSE, FALSE);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(e, s->pos, FALSE, FALSE, FALSE, 0.0f);
        ENTITY::SET_ENTITY_ROTATION(e, s->rot, 2, TRUE);
        poses::hold(e, s->pose, 1);
    }
    for (const Entity& e : over) g_falls.forget(e);
}

void stopFalls() {
    for (const auto& [e, track] : g_falls.tracks())
        if (ENTITY::DOES_ENTITY_EXIST(e)) ENTITY::FREEZE_ENTITY_POSITION(e, FALSE);
    g_falls.clear();
}

void clearGhosts() {
    for (GhostProj& g : g_ghosts) {
        if (!g.obj.valid() || !ENTITY::DOES_ENTITY_EXIST(g.obj)) continue;
        Entity e = g.obj;
        ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&e));
    }
    g_ghosts.clear();
}

// Also runs when the plugin is unloaded in the middle of a rewind, so nobody stays frozen.
void letGo() {
    stopFalls();
    clearGhosts();
    audio::stopRewind();
    if (!g_rewinding) return;
    g_rewinding = false;
    effect::end();
    giveViewBack();
    for (Active& a : g_active) {
        if (a.live.gone || !ENTITY::DOES_ENTITY_EXIST(a.e)) continue;
        if (a.live.hidden) {
            if (a.live.isVehicle) withRiders(a.e, [](Entity e) { ENTITY::SET_ENTITY_VISIBLE(e, TRUE); });
            else ENTITY::SET_ENTITY_VISIBLE(a.e, TRUE);
            a.live.hidden = false;
        }
        if (!a.live.gameFrozen) freeze(a.e, a.live, false);  // a mission may have frozen it
    }
    poses::show();  // nothing held
    particles::resume();
    g_undone = explosions::resume(g_cursor);
    ENTITY::SET_ENTITY_INVINCIBLE(g_player, FALSE);
    poses::clothTime(1);
    MISC::SET_TIME_SCALE(1.0f);
}

// Which of the recorded objects are pieces of a vehicle or of another object. Engine-flagged fragment pieces
// (CObject+0x101 & 0x40, owner from C0A+0x27C) are already marked in startRewind; this fallback catches any remaining ones.
void findDebris() {
    static Entity all[4096];
    static std::set<uint64_t> pieces;  // models once seen coming off a vehicle
    int exact = 0;
    std::vector<Active*> newborn;
    std::set<Entity, EntityOrder> fresh;
    for (Active& a : g_active) {
        if (!a.live.isObject || a.live.isProjectile) continue;
        if (a.live.debris) {
            exact++;
            fresh.insert(a.e);
        } else if (a.track->front().born) {
            newborn.push_back(&a);
            fresh.insert(a.e);
        }
    }
    int found = 0;
    if (!newborn.empty()) {
        std::multimap<uint64_t, Vector3> older;
        const int count = std::min(worldGetAll(VH_WORLD_OBJECTS, all, 4096), 4096);
        for (int i = 0; i < count; i++) if (!fresh.count(all[i])) older.emplace(entityModelKey(all[i]), ENTITY::GET_ENTITY_COORDS(all[i], TRUE));
        for (Active* a : newborn) {
            const State& birth = a->track->front();
            const uint64_t model = entityModelKey(a->e);
            float nearest = 1e9f;
            bool same = false;
            for (const Active& v : g_active) {
                if (!v.live.isVehicle && (!v.live.isObject || v.live.isProjectile || v.track->front().born)) continue;
                if (!Timeline::brokeNear(*v.track, birth.pos, birth.t)) continue;
                const auto then = Timeline::at(*v.track, birth.t);
                const float d = then ? distance(then->pos, birth.pos) : 1e8f;
                const bool its = entityModelKey(v.e) == model;
                if ((!v.live.isVehicle && !its) || its < same || (its == same && d >= nearest)) continue;
                same = its, nearest = d, a->live.owner = v.e;
            }
            // What is left of a broken fence or bin stands right there and has the model of its pieces.
            const auto [from, to] = older.equal_range(model);
            const bool ofMap = std::any_of(from, to, [&](const auto& o) { return distance(o.second, birth.pos) < 5.0f; });
            if (nearest > 1e8f || (ofMap && !same && !pieces.count(model))) continue;
            a->live.debris = true;
            pieces.insert(model);
            found++;
        }
    }
    if (exact > 0 || !newborn.empty()) {
        char line[128];
        snprintf(line, sizeof(line), "Rewind: %d exact fragments + %d of %zu new objects are pieces of a vehicle or an object", exact, found, newborn.size());
        logLine(line);
    }
}

void startRewind() {
    effect::begin();
    g_whole.clear();
    g_putOut.clear();
    g_active.clear();
    g_staticMended = g_staticUnseen = 0;
    for (BrokenRef& br : g_brokenRefs) br.fixed = false;
    clearGhosts();
    stopFalls();
    g_easing.clear();
    g_policeUntil = 0;
    endCalm();
    g_watchUntil = g_wipeUntil = 0;
    police::forget();
    clothes::forget();
    g_push.clear();
    g_starts.clear();
    g_rewinding = true;
    audio::startRewind();
    g_applyMs = g_worstApplyMs = 0;
    g_projUndone = 0;
    g_bulletsDrawn = 0;
    g_worstJump = 0;
    g_effectsUndone = g_marksUndone = g_burnsUndone = 0;
    world::rememberMarks(g_clock);
    const State* me = g_timeline.last(g_player);
    g_seatNow = me ? me->vehicle : Entity{};
    ENTITY::SET_ENTITY_INVINCIBLE(g_player, TRUE);
    int peds = 0, vehicles = 0, posed = 0, objects = 0, pedsInGame = 0, vehiclesInGame = 0, most = 0;
    // Collect exploded projectiles (up to 8 most recent) so we can respawn real 3D props for their reverse flight.
    struct DeadProj { const Timeline::Track* track; uint64_t modelKey; Vector3 pos; double tEnd; };
    std::vector<DeadProj> deadProjs;
    g_active.reserve(g_timeline.tracks().size());
    // Build a flat list of currently existing entities (vehicles first so peds find their car in place).
    for (const bool wantVehicles : {true, false}) {
        for (const auto& [e, track] : g_timeline.tracks()) {
            const State& back = track.back();
            if (back.isVehicle != wantVehicles) continue;
            (back.isObject ? objects : back.isVehicle ? vehicles : peds)++;
            posed += back.pose != nullptr;
            if (!ENTITY::DOES_ENTITY_EXIST(e)) {
                if (back.isProjectile && back.modelKey != 0) deadProjs.push_back({&track, back.modelKey, back.pos, back.t});
                continue;
            }
            Active a;
            a.e = e;
            a.track = &track;
            a.live.isVehicle = back.isVehicle;
            a.live.isObject = back.isObject;
            a.live.isProjectile = back.isProjectile;
            a.live.gameFrozen = ENTITY::_IS_ENTITY_FROZEN(e);
            a.live.damage.dead = ENTITY::IS_ENTITY_DEAD(e);
            if (back.isVehicle) {
                readDamage(e, a.live.damage);
                a.live.dents = a.live.damage.body;
                for (int i = 0; i < kDoors; i++) a.live.damage.door[i] = VEHICLE::GET_VEHICLE_DOOR_ANGLE_RATIO(e, i);
            } else if (back.isObject) {
                a.live.damage.brokenParts = readObjectBroken(e), a.live.damage.groups = world::objectGroups(e);
                if (!back.isProjectile && track.front().isFragment) {
                    a.live.debris = true;
                    a.live.owner = track.front().owner;
                }
            }
            g_active.push_back(std::move(a));
        }
    }
    findDebris();
    if (!deadProjs.empty()) {
        std::sort(deadProjs.begin(), deadProjs.end(), [](const DeadProj& a, const DeadProj& b) { return a.tEnd > b.tEnd; });
        const size_t limit = std::min<size_t>(deadProjs.size(), 8);
        for (size_t i = 0; i < limit; i++) {
            Object obj{};
            if (spawnObject(deadProjs[i].modelKey, deadProjs[i].pos, &obj) && obj.valid()) {
                ENTITY::SET_ENTITY_COLLISION(obj, FALSE, FALSE, FALSE);
                ENTITY::FREEZE_ENTITY_POSITION(obj, TRUE);
                ENTITY::SET_ENTITY_VISIBLE(obj, FALSE);
            }
            g_ghosts.push_back({obj, deadProjs[i].track, false});
        }
    }
    poolCapacity(VH_WORLD_PEDS, &pedsInGame, &most);
    poolCapacity(VH_WORLD_VEHICLES, &vehiclesInGame, &most);
    int late = 0;  // around, but not looked at lately: they will not go back
    for (const Around& a : g_around) {
        const State* last = a.kind == VH_WORLD_OBJECTS ? nullptr : g_timeline.last(a.e);
        late += a.kind != VH_WORLD_OBJECTS && (!last || g_clock - last->t > kGone) && ENTITY::DOES_ENTITY_EXIST(a.e);
    }
    int hpUsed = 0, hpCap = 0;
    char hpText[48];
    if (world::handlePool(&hpUsed, &hpCap)) snprintf(hpText, sizeof(hpText), "%d/%d (+%d made)", hpUsed, hpCap, world::handlesMade());
    else snprintf(hpText, sizeof(hpText), "%d made", world::handlesMade());
    char line[320];
    snprintf(line, sizeof(line), "Rewind: start, %.1f s recorded, %zu live (%d of %d peds, %d of %d vehicles, %d objects, %d with bones, %d peds and vehicles missed), handles %s, recording %.2f ms (worst %.2f)",
             g_clock - oldest(), g_active.size(), peds, pedsInGame, vehicles, vehiclesInGame, objects, posed, late, hpText, g_sampleMs, g_worstMs);
    g_worstMs = 0;
    logLine(line);
    openTrace();
}

// A ped goes on with what it was doing at S, unless it still is. TRUE: it was given that back.
bool resume(const Active& a, const State& s, double cursor) {
    if (g_falls.last(a.e)) return false;
    // Nobody drags them out any more, but their half of it would play on alone.
    if (s.jacked || a.track->back().jacked) {
        TASK::CLEAR_PED_TASKS_IMMEDIATELY(a.e, FALSE, FALSE);
        if (s.vehicle.valid() && ENTITY::DOES_ENTITY_EXIST(s.vehicle)) PED::SET_PED_INTO_VEHICLE(a.e, s.vehicle, s.seat);
        logLine("Rewind: a ped no longer dragged out of their car");
        if (s.jacked) return false;  // what they did then was being dragged out
    }
    const tasks::Doing now_ = tasks::read(a.e, nullptr, false);
    bool moving = false;
    float speed = 0;
    if (s.vehicle.valid()) {
        const auto car = g_timeline.at(s.vehicle, cursor);
        if (car && !car->rails) speed = std::hypot(car->vel.x, car->vel.y);
        moving = speed > kCarMoves;
        if (moving && s.seat == -1) VEHICLE::SET_VEHICLE_ENGINE_ON(s.vehicle, TRUE, TRUE, FALSE);
    }
    if (!a.live.revived && !PED::IS_PED_HUMAN(a.e)) return false;  // a fish given its own task back stops swimming
    // The same task may have moved on since (e.g., bumped on foot, parked, got out): check both main task and sub-task chain.
    if (!a.live.revived && (ENTITY::IS_ENTITY_A_MISSION_ENTITY(a.e) || !s.doing.copy)) return false;  // a mission directs its own
    if (tasks::same(now_, s.doing) && now_.chain == s.doing.chain) return false;
    // What it reacts to now (main event or secondary look-at/flinch) had not happened then.
    if (now_.slot >= 0 && now_.slot < 3) TASK::CLEAR_PED_TASKS(a.e, TRUE, FALSE);
    TASK::CLEAR_PED_SECONDARY_TASK(a.e);
    char line[160];
    const bool given = tasks::give(a.e, s.doing);
    snprintf(line, sizeof(line), "Rewind: ped %llx task %x in %d -> %x in %d, car at %.1f m/s%s", a.e.b, now_.type, now_.slot, s.doing.type, s.doing.slot,
             speed, given ? "" : ", NOT given back");
    logLine(line);
    if (!given && a.live.revived) {
        if (!s.vehicle.valid()) TASK::TASK_WANDER_STANDARD(a.e, 10.0f, 10);
        else if (s.seat == -1) TASK::TASK_VEHICLE_DRIVE_WANDER(a.e, s.vehicle, 15.0f, 786603, FALSE);
    }
    return given;
}

std::string told(const std::shared_ptr<const police::Known>& k) {
    if (!k) return "?";
    int red = 0;
    for (const police::Record& r : k->records) red = std::max(red, police::level(r));
    return std::to_string(k->stars) + " stars, searched " + std::to_string(red) + (k->inSight ? ", in sight" : "");
}

// Which things stay broken though a piece of them was undone, by model: tells what the repair does not reach.
void tellUnmended(const std::vector<Entity>& undone) {
    std::set<Entity, EntityOrder> told;
    for (const Active& a : g_active) {
        const Entity& owner = a.live.owner;
        if (!a.live.debris || std::find(undone.begin(), undone.end(), a.e) == undone.end()) continue;
        if (owner.valid() && (g_whole.count(owner) || !told.insert(owner).second)) continue;
        const bool there = owner.valid() && ENTITY::DOES_ENTITY_EXIST(owner);
        char line[128];
        snprintf(line, sizeof(line), "Rewind: a piece undone, its owner not mended: %s, model %llx, broken %d", owner.valid() ? there ? "there" : "gone" : "of the map (maybe mended, see the count)",
                 there ? static_cast<unsigned long long>(entityModelKey(owner)) : 0ull, there ? world::objectBrokenCount(owner) : -1);
        logLine(line);
    }
}

bool still(const State& s) { return std::hypot(s.vel.x, s.vel.y, s.vel.z) < 0.05f; }

void finishRewind(double cursor) {
    std::vector<std::pair<Active*, State>> there;
    std::vector<Entity> removeProj;
    int mounted = 0, doors = 0, sent = 0, notYet = 0;
    there.reserve(g_active.size());
    for (Active& a : g_active) {
        if (a.live.mounted) mounted++;
        if (a.live.gone || a.live.mounted) continue;
        if (unborn(a, cursor)) {
            removeProj.push_back(a.e);
            continue;
        }
        if (a.live.isVehicle && a.live.hidden) {  // now, before the game thaws it inside another car
            withRiders(a.e, remove);
            notYet++;
            continue;
        }
        if (auto s = Timeline::at(*a.track, cursor)) there.push_back({&a, std::move(*s)});
    }
    const int ghosts = static_cast<int>(g_ghosts.size());
    int ghostsSpawned = 0;
    for (const GhostProj& g : g_ghosts) if (g.obj.valid()) ghostsSpawned++;
    // What stood still goes on standing until something touches it: woken up, a post torn out of the ground would fall.
    for (const auto& [a, s] : there)
        if (s.isObject && ENTITY::DOES_ENTITY_EXIST(a->e)) OBJECT::SET_ACTIVATE_OBJECT_PHYSICS_AS_SOON_AS_IT_IS_UNFROZEN(a->e, !still(s));
    g_marksUndone += world::undoMarks(cursor), g_burnsUndone += world::undoBurns(cursor);
    letGo();
    WAIT(0);  // a frozen entity takes no speed: let the game thaw them first
    EVENT::REMOVE_ALL_SHOCKING_EVENTS(FALSE);  // an undone explosion would still scare people now
    for (const Vector3& at : g_putOut) FIRE::STOP_FIRE_IN_RANGE(at, kFire);
    for (Entity e : removeProj) {
        if (!ENTITY::DOES_ENTITY_EXIST(e)) continue;
        remove(e);
        g_projUndone++;
    }
    applyLoadout(cursor);
    while (g_loadout.size() > 1 && g_loadout.back().t > cursor) g_loadout.pop_back();
    while (!g_bullets.empty() && g_bullets.back().tStart > cursor) g_bullets.pop_back();
    for (BulletTrack& b : g_bullets) b.decalCleared = false;
    int unseen = 0, mended = 0, switched = 0, revived = 0, stillDead = 0, fixed = 0, stillWrecked = 0, unseated = 0, objects = 0;
    g_easing.clear();
    keepFalls(there, cursor);
    for (const auto& [a, s] : there) {
        const Entity& e = a->e;
        const Live& live = a->live;
        if (!ENTITY::DOES_ENTITY_EXIST(e)) continue;
        const bool dead = ENTITY::IS_ENTITY_DEAD(e);
        // Never register easing on top of a ped actively driven by g_falls (they would fight over the skeleton).
        if (s.pose && !g_falls.last(e)) g_easing[e] = {s.pose, kEaseSeconds, kEaseSeconds};
        if (s.isObject) {
            objects++;
            mended += live.repaired;
            unseen += live.repaired && !ENTITY::IS_ENTITY_VISIBLE(e);
        } else if (s.isVehicle) {
            if (s.rails) setRailSpeed(e, s.railSpeed);
            if (s.wheelCount > 0) world::writeWheels(e, s.wheels, s.wheelCount, true);
            doors += putDoors(e, s, nullptr);
            if (live.repaired && !s.dead && VEHICLE::GET_VEHICLE_ENGINE_HEALTH(e) < s.engine) VEHICLE::SET_VEHICLE_ENGINE_HEALTH(e, s.engine);
            if (!s.dead && s.switches[0] && (live.repaired || !world::engineOn(e))) {
                g_noStart |= world::mendEngine(e, s.fuel);
                g_starts.push_back({e, s.fuel, 0});
            }
            for (int i = 0; i < kSwitches; i++) {
                if (s.dead || kSwitch[i].read(e) == s.switches[i]) continue;
                kSwitch[i].write(e, s.switches[i]);
                switched++;
            }
            if (live.repaired) (dead && !s.dead ? stillWrecked : fixed)++;
        } else if (!s.dead && !dead) {
            if (ENTITY::GET_ENTITY_HEALTH(e) < s.health) heal(e, s.health);
            const int curPara = e == g_player ? PED::GET_PED_PARACHUTE_STATE(e) : -1;
            if (s.flying) {
                // Keep airborne birds flying instead of dropping like stones when thawed in mid-air.
                ENTITY::SET_ENTITY_COORDS_NO_OFFSET(e, s.pos, FALSE, FALSE, FALSE, 0.0f);
                const float hSpeed = std::sqrt(s.vel.x * s.vel.x + s.vel.y * s.vel.y);
                Vector3 dir = hSpeed > 0.5f ? Vector3{s.vel.x / hSpeed, s.vel.y / hSpeed, 0.0f} : ENTITY::GET_ENTITY_FORWARD_VECTOR(e);
                const float dLen = std::sqrt(dir.x * dir.x + dir.y * dir.y);
                if (dLen > 0.01f) dir.x /= dLen, dir.y /= dLen;
                else dir = Vector3{1.0f, 0.0f, 0.0f};
                const Vector3 dest{s.pos.x + dir.x * 60.0f, s.pos.y + dir.y * 60.0f, s.pos.z + 2.0f};
                TASK::TASK_FLY_TO_COORD(e, std::clamp(hSpeed, 4.0f, 15.0f), dest, FALSE, FALSE);
                ENTITY::SET_ENTITY_VELOCITY(e, Vector3{s.vel.x, s.vel.y, std::max(s.vel.z, 0.5f)});
            } else if ((s.parachute == 1 || s.parachute == 2) && curPara < 1) {
                TASK::TASK_PARACHUTE(e, TRUE, TRUE);
                PED::FORCE_PED_TO_OPEN_PARACHUTE(e);
            } else if ((s.freeFall || s.parachute == 0) && curPara >= 1) {
                TASK::CLEAR_PED_TASKS_IMMEDIATELY(e, FALSE, FALSE);
            } else if (e != g_player) {
                revived += live.revived;
                sent += resume(*a, s, cursor);
            }
        } else if (!s.dead) {
            stillDead++;
        }
        if (s.vehicle.valid()) {
            if (!seated(e, s.vehicle)) unseated++;
        } else if (!live.gameFrozen && !s.rails && !s.flying && !g_falls.last(e) && !(s.isObject && still(s))) {
            ENTITY::SET_ENTITY_VELOCITY(e, s.vel);
            if (s.isObject || s.isVehicle) ENTITY::SET_ENTITY_ANGULAR_VELOCITY(e, Timeline::spinAt(*a->track, cursor));
            if (s.isVehicle && std::hypot(s.vel.x, s.vel.y) > kCarMoves) g_push.push_back({e, s.vel});
        }
    }
    g_pushUntil = cursor + kPushSeconds;
    g_startUntil = cursor + kStartSeconds;
    tellUnmended(removeProj);
    bool calmNext = false;
    const std::shared_ptr<const police::Known> policeBefore = g_moments.empty() ? nullptr : g_moments.back().police;
    const std::shared_ptr<const clothes::Look> clothesBefore = g_moments.empty() ? nullptr : g_moments.back().clothes;
    while (g_moments.size() > 1 && g_moments.back().t > cursor) g_moments.pop_back();
    if (!g_moments.empty()) {
        const Moment& then = g_moments.back();
        g_police = then.police, g_policeUntil = cursor + kPoliceHold;
        calmNext = g_police && g_police->stars == 0 && g_police->records.empty();
        g_clothes = then.clothes;
        // Not across midnight: that would also need the date back.
        if (then.hours <= CLOCK::GET_CLOCK_HOURS()) CLOCK::SET_CLOCK_TIME(then.hours, then.minutes, then.seconds, FALSE);
    }
    const int statsUndone = stats::rewindTo(cursor);
    const poses::Stats bones = poses::stats();
    const particles::Stats smoke = particles::stats();
    const audio::Stats snd = audio::stats();
    char line[384];
    snprintf(line, sizeof(line), "Rewind: smoke, %d clouds (%d more on the graphics card), %.1f MB, %d particles put back in the last frame (no room for %d), %d effects, %d kept alive (%d evicted), worst %.2f ms; %d explosions undone, %d proj undone (%d/%d ghosts), %d bullets (%d drawn), %d objects put back",
             smoke.emitters, smoke.gpuEmitters, smoke.bytes / 1e6, smoke.restored, smoke.clipped, smoke.effects, smoke.held, smoke.evicted, smoke.worstMs, g_undone, g_projUndone, ghostsSpawned, ghosts, static_cast<int>(g_bullets.size()), g_bulletsDrawn, objects);
    logLine(line);
    snprintf(line, sizeof(line), "Rewind: end, %.1f s back, revived %d (still dead %d), fixed %d (still wrecked %d), not back in their seat %d, poses %d of %d (remapped %d, followed %d, other %d, wheels %d, clothes %d + %d), stats undone %d, audio %d Hz %dch in %d streams (%.1f s left, %d cb), apply %.2f ms (worst %.2f), fireGuard %d",
             g_clock - cursor, revived, stillDead, fixed, stillWrecked, unseated, bones.applied, bones.passes, bones.remapped, bones.followed, bones.otherLayout, bones.wheeled, bones.framed, bones.copied, statsUndone, snd.sampleRate, snd.channels, snd.streams, snd.secondsRecorded, snd.callbacks, g_applyMs, g_worstApplyMs, explosions::crashesAvoided());
    logLine(line);
    snprintf(line, sizeof(line), "Rewind: police %s -> %s, %d peds given their task back (%d tasks kept), %d doors and %d switches put back, %d objects mended (%d still hidden), %d pieces of cargo back on, %d cars not come yet, furthest jump of an object %.2f m%s",
             told(policeBefore).c_str(), told(g_police).c_str(), sent, tasks::held(), doors, switched, mended + g_staticMended, unseen + g_staticUnseen, mounted, notYet, g_worstJump, g_clothes != clothesBefore ? ", dressed as then" : "");
    logLine(line);
    if (g_trace) fclose(g_trace), g_trace = nullptr;
    g_active.clear();
    g_around.clear();
    g_brokenRefs.erase(std::remove_if(g_brokenRefs.begin(), g_brokenRefs.end(), [&](const BrokenRef& b) { return b.t > cursor; }),
                       g_brokenRefs.end());
    for (BrokenRef& br : g_brokenRefs) br.fixed = false;
    g_timeline.cut(cursor);
    g_clock = cursor;
    g_wipeUntil = cursor + kWipe;
    if (calmNext) calm(), g_letGoAt = cursor, g_watchUntil = cursor + kWatch;
    g_effects.erase(std::remove_if(g_effects.begin(), g_effects.end(), [&](const Seen& e) { return e.from > cursor; }), g_effects.end());
    for (Seen& e : g_effects) e.to = std::min(e.to, cursor);
    logLine(("Rewind: player's bones, " + poses::drift()).c_str());
    logLine(("Rewind: screen effects ended " + std::to_string(g_effectsUndone) + ", player health " + std::to_string(ENTITY::GET_ENTITY_HEALTH(g_player)) + ", bad cloth points " + std::to_string(world::badCloth()) + ", sounds from nowhere " + std::to_string(world::badSounds()) + ", marks on the ground undone " + std::to_string(g_marksUndone) + ", burns " + std::to_string(g_burnsUndone) + " (" + std::to_string(g_putOut.size()) + " explosions)").c_str());
}

void ease(double dt) {
    for (auto it = g_easing.begin(); it != g_easing.end();) {
        Ease& ease = it->second;
        ease.left -= dt;
        if (ease.left <= 0 || !ENTITY::DOES_ENTITY_EXIST(it->first)) { it = g_easing.erase(it); continue; }
        poses::hold(it->first, ease.pose, static_cast<float>(ease.left / ease.total));
        ++it;
    }
}

void drawOverlay(double cursor, double start) {
    const float left = static_cast<float>((cursor - oldest()) / kHistorySeconds);
    if (effect::kind() == effect::Kind::Basic) {
        drawRect(0, 0, 1, 1, 0x2E6BFF26);
        const float line = static_cast<float>(1.0 - std::fmod(now() * 0.7, 1.0));  // a tape line that runs up the screen
        drawRect(0, line, 1, 0.012f, 0xFFFFFF18);
    }
    char text[64];
    snprintf(text, sizeof(text), "<<  -%.1f s", start - cursor);
    drawText(text, 0.5f, 0.055f, 0.045f, 0xFFFFFFFF, 1);
    drawRect(0.35f, 0.115f, 0.30f, 0.008f, 0x00000090);
    drawRect(0.35f, 0.115f, 0.30f * left, 0.008f, 0x7FB2FFFF);
}

// ---- The script ----

// The copies of tasks are the game's memory: they go back while it still listens.
void unload() {
    letGo();
    effect::uninstall();
    world::uninstall();
    endCalm();
    if (g_cam >= 0 && CAM::DOES_CAM_EXIST(g_cam)) CAM::DESTROY_CAM(g_cam, FALSE);
    g_active.clear();
    g_falls.clear();
    g_timeline.clear();
}

bool buttonsHeld(double dt) {
    static double held = 0;
    VhPad pad = {};
    getPadState(&pad);
    const bool l3 = pad.buttons & kLeftStick, r3 = pad.buttons & kRightStick;
    // The game does not get the second stick of the combo, and nothing but START and the camera during a rewind.
    if (g_rewinding) holdGamePad(g_module, "Rewind", (0xFFFFu & ~kStart & ~0x0C00u) | VH_PADMASK_LT | VH_PADMASK_RT | VH_PADMASK_LEFT_STICK);
    else if (l3 || r3) holdGamePad(g_module, "Rewind", l3 && r3 ? kLeftStick | kRightStick : l3 ? kRightStick : kLeftStick);
    // Both sticks within one frame: the game had them before the hold, and they are its focus mode in a car.
    static bool focused = false;
    const bool focus = PLAYER::IS_SPECIAL_ABILITY_ACTIVE(g_player, kFocus);
    if (!l3 && !r3 && !g_rewinding) focused = focus;
    else if (l3 && r3 && focus && !focused) {
        PLAYER::_SPECIAL_ABILITY_SET_DISABLED(g_player, kFocus, TRUE);
        PLAYER::_SPECIAL_ABILITY_SET_DISABLED(g_player, kFocus, FALSE);
    }
    held = l3 && r3 ? held + dt : 0;
    return g_key || held >= kHoldSeconds;
}

void scriptMain() {
    g_bones = poses::install(g_module);
    g_smoke = particles::install(g_module);
    const bool law = police::install(), dress = clothes::install();
    g_blasts = explosions::install(g_module);
    g_bulletHook = world::install(g_module);
    g_audio = audio::install(g_module);
    g_stats = stats::install(g_module);
    effect::install(g_module);
    char line[192];
    snprintf(line, sizeof(line), "Rewind: loaded, hold L3 + R3 or Page Down. Bones %s, smoke %s, explosions %s, bullets %s, audio %s, stats %s, police %s, clothes %s",
             g_bones ? "on" : "OFF", g_smoke ? "on" : "OFF", g_blasts ? "on" : "OFF", g_bulletHook ? "on" : "OFF",
             g_audio ? "on" : "OFF", g_stats ? "on" : "OFF", law ? "on" : "OFF", dress ? "on" : "OFF");
    logLine(line);
    double last = now(), cursor = 0;
    for (;; WAIT(0)) {
        const double t = now(), dt = std::min(t - last, 0.1);
        last = t;
        const Ped me = PLAYER::PLAYER_PED_ID();
        const bool unfit = !me.valid() || ENTITY::IS_ENTITY_DEAD(me) || CAM::IS_SCREEN_FADED_OUT();
        if (unfit || me != g_player) {
            letGo();
            g_active.clear();
            g_timeline.clear();
            g_brokenRefs.clear();
            g_moments.clear();
            g_shots.clear();
            g_effects.clear();
            g_policeUntil = 0;
            endCalm();
            g_watchUntil = g_wipeUntil = 0;
            g_starts.clear();
            g_clothes = nullptr;
            clothes::forget();
            g_loadout.clear();
            g_bullets.clear();
            g_around.clear();
            g_hung.clear();
            particles::clear();
            audio::clear();
            stats::clear();
            g_player = me;
            if (unfit) continue;
        }
        const bool held = buttonsHeld(dt);
        if (!g_rewinding) {
            g_clock += dt;
            particles::clock(g_clock);
            world::watchBurns(g_clock);
            explosions::clock(g_clock);
            stats::clock(g_clock);
            ease(dt);
            playFalls();
            pushOn();
            startEngines();
            if (g_clock < g_policeUntil) goPolice(g_police);
            watchPolice();
            if (g_clock < g_wipeUntil) wipeMarks();
            if (g_clothes && clothes::goTo(g_player, *g_clothes, now())) g_clothes = nullptr;
            effect::frame(g_player, nullptr, dt);
            g_effectAt = t;
            poses::show();
            record();
            if (!held || g_clock - oldest() < 0.2) continue;
            startRewind();
            cursor = g_clock;
        }
        if (!held) {
            finishRewind(cursor);
            last = now();
            continue;
        }
        cursor = std::max(cursor - dt * kRewindSpeed, oldest());
        poses::clothTime(kWorldSpeed);
        MISC::SET_TIME_SCALE(kWorldSpeed);  // the game resets it, so every frame
        particles::clock(g_clock);
        explosions::clock(g_clock);
        apply(cursor);
        drawOverlay(cursor, g_clock);
    }
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        scriptRegister(module, scriptMain);
        scriptRegisterAdditionalThread(module, effect::makeCopies);
        unloadHandlerRegister(module, unload);
        keyboardHandlerRegister(onKey);
    } else if (reason == DLL_PROCESS_DETACH) {
        world::uninstall();
        keyboardHandlerUnregister(onKey);
        tasks::abandon();
        scriptUnregister(module);
    }
    return TRUE;
}
