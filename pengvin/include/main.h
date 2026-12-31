// SPDX-License-Identifier: GPL-3.0-or-later
// ViceHook SDK interface for the Tenet-VI PengVIn port: the subset of the Windows ViceHook
// API (SDK/inc/main.h of the upstream release) that Tenet-VI calls, declared for Linux and
// implemented over PengVIn's native mod HostApi in pengvin/src/vh_shim.cpp.
//
// The native ViceHook PengVIn port ships the same interface (mods/vicehook/sdk/inc,
// "native PengVIn Linux Mod ABI v1 backend"); this header keeps the port self-contained and
// pinned to what Tenet-VI actually uses:
//   scripts as fibers, natives by 64-bit id, detour hooks on the title image, merged pad
//   state in the XINPUT_GAMEPAD bit layout Tenet's constants expect, normalized drawing,
//   the title image and its PE timestamp, and the unload handler.
#pragma once

#include "windows.h"

#include "types.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#define VH_API extern "C"
#else
#define VH_API extern
#endif

// VH_STATIC_ASSERT comes from types.h, as in the upstream SDK.

// ---- Scripts / fibers ------------------------------------------------------------------------

VH_API void scriptRegister(HMODULE module, void (*main)());
VH_API void scriptUnregister(HMODULE module);
VH_API void scriptRegisterAdditionalThread(HMODULE module, void (*main)());
VH_API void scriptWait(DWORD ms);
#define WAIT(ms) scriptWait(ms)

// ---- Natives ----------------------------------------------------------------------------------

VH_API void nativeInit(uint64_t id);
VH_API void nativePush64(uint64_t cell);
VH_API uint64_t* nativeCall();
VH_API BOOL nativeExists(uint64_t id);

// ---- Keyboard and pad --------------------------------------------------------------------------

typedef void (*KeyboardHandler)(DWORD key, WORD repeats, BYTE scanCode, BOOL isExtended,
                                BOOL isWithAlt, BOOL wasDownBefore, BOOL isUpNow);
VH_API void keyboardHandlerRegister(KeyboardHandler handler);
VH_API void keyboardHandlerUnregister(KeyboardHandler handler);

// The merged pad state in the bit layout Tenet-VI checks (its kLeftShoulder/kRightShoulder/
// kStart constants): sticks -32768..32767 with up and right positive, triggers 0..255.
typedef struct VhPad {
    WORD buttons;
    BYTE leftTrigger, rightTrigger;
    SHORT thumbLX, thumbLY, thumbRX, thumbRY;
} VhPad;
VH_STATIC_ASSERT(sizeof(VhPad) == 12, "VhPad keeps its size for good");
VH_API BOOL getPadState(VhPad* out);

#define VH_PAD_XBOX 1
#define VH_PAD_PLAYSTATION 2
#define VH_PAD_OTHER 3
VH_API int getPadKind();

// Keeps the pad buttons, triggers and sticks in MASK from the game for this frame, called
// every frame from any thread. On this port the button bits are honoured through the host's
// on_gamepad consumption; the VH_PADMASK_* trigger and stick pseudo-bits are not enforceable
// yet and are logged once when first asked for.
#define VH_PADMASK_LT 0x10000
#define VH_PADMASK_RT 0x20000
#define VH_PADMASK_LEFT_STICK 0x40000
#define VH_PADMASK_RIGHT_STICK 0x80000
VH_API BOOL holdGamePad(HMODULE module, const char* owner, uint32_t mask);

// ---- Drawing (normalized 0..1 of the screen, as ViceHook) ---------------------------------------

VH_API void drawRect(float x, float y, float w, float h, uint32_t rgba);
VH_API void drawLine(float x1, float y1, float x2, float y2, float width, uint32_t rgba);
VH_API void drawText(const char* utf8, float x, float y, float size, uint32_t rgba, int align);

// ---- World enumeration (the fallback paths; Tenet's own pool reader is the primary one) ---------

#define VH_WORLD_PEDS 0
#define VH_WORLD_VEHICLES 1
#define VH_WORLD_OBJECTS 2
#define VH_WORLD_PICKUPS 3
VH_API int worldGetAll(int kind, Entity* out, int cap);
VH_API BOOL poolCapacity(int kind, int* used, int* max);

// ---- Spawning -------------------------------------------------------------------------------------

// Creates an object, vehicle or ped and waits for it: only from a script fiber. On this port
// the spawn waits are not available yet (they need ViceHook's own create-and-wait); the calls
// answer FALSE, which Tenet-VI handles by leaving the rebirth out, and say so once in the log.
VH_API BOOL spawnObject(uint64_t modelKey, Vector3 pos, Object* out);
VH_API BOOL spawnVehicle(uint64_t modelKey, Vector3 pos, float heading, Vehicle* out);
VH_API BOOL spawnPed(uint64_t modelKey, Vector3 pos, float heading, Ped* out);

// Outfits — ViceHook's collection-based dressing, same signatures as the SDK. Script thread
// only: from a script fiber. outfitSave keeps a copy of what PED wears now (an outfit id, or 0
// when the game gave none); outfitApply puts a saved outfit on PED; outfitRelease drops the copy;
// spawnPedOutfit is spawnPed plus outfitApply. This port drives the game's own outfit-collection
// natives — the mechanism ViceHook and VISE use — so upstream's effect.cpp calls work unchanged.
VH_API uint32_t outfitSave(Ped ped);
VH_API BOOL outfitApply(Ped ped, uint32_t outfit);
VH_API void outfitRelease(uint32_t outfit);
VH_API BOOL spawnPedOutfit(uint64_t modelKey, Vector3 pos, float heading, uint32_t outfit, Ped* out);

// ---- Named game fields (ViceHook's field system; stats.cpp's relationship and heat extras) -------

VH_API BOOL gameFieldGet(Entity e, const char* name, double* value);
VH_API BOOL gameFieldSet(Entity e, const char* name, double value);

// ---- Vehicle parts -----------------------------------------------------------------------------------

VH_API int getVehicleParts(Vehicle vehicle, uint32_t* out, int cap);
VH_API BOOL addVehiclePart(Vehicle vehicle, uint32_t part);
VH_API BOOL removeVehiclePart(Vehicle vehicle, uint32_t part);

// ---- Host info ------------------------------------------------------------------------------------

// The title image's PE timestamp. Tenet-VI gates every RVA-based feature on 1794606036.
VH_API uint32_t getGameVersion();
VH_API void* getGameImage(size_t* size);
VH_API void logLine(const char* utf8);
VH_API BOOL memRead(const void* address, void* out, size_t size);

// ---- Hooks ----------------------------------------------------------------------------------------

// A detour on a title function. Returns a positive id, or <= 0 when refused (wrong bytes at
// the target, not title code, ...). *original receives a trampoline to the real function.
VH_API int hookInstall(HMODULE module, void* target, void* detour, void** original,
                       const void* expected, int expectedSize);
VH_API BOOL hookRemove(int id);

// ---- Unload ----------------------------------------------------------------------------------------

VH_API void unloadHandlerRegister(HMODULE module, void (*handler)());