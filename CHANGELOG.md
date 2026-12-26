**English** | [Français](./CHANGELOG.fr.md)

# Changelog — Tenet-VI (GTA VI)

This file tracks **every version** of the mod, from newest at the top to oldest at the bottom. It is structured to remain readable across hundreds of releases.

## Conventions

- **Versioning (`vMAJOR.MINOR.PATCH`):**
  - `MAJOR`: full milestone (e.g. `v1.0.0` once all core subsystems are stable).
  - `MINOR`: new feature or subsystem overhaul.
  - `PATCH`: bug fix, crash fix, tuning, or optimization.
- **Required status on every version:**
  - `✅ Tested in-game`: verified in the real game (with observations / measurements).
  - `🧪 Built offline`: compiles and passes automated tests, not yet verified in-game.
  - `🚧 In progress`: active work, not yet finalized.
- **Standard sections** (include only those that apply): *Added*, *Fixed*, *Optimizations*, *Known issues & limitations*, *Verification / Measurements*.
- **Long-term archiving:** when a minor/major series exceeds **30 entries** (or on each major version bump), older entries are moved to `docs/changelog/vX.Y.md` and linked under **Archives** at the bottom of this file.

---

## v0.8.7 — 2026-12-26
**Status:** ✅ Tested in-game (recreated vehicles, drivers, headlights, vehicle Sandevistan copies, explosions/wheels, and NPC reactions verified in-game; 8/8 offline tests; FPS optimization still open)

### Fixed
- **Recreated vehicles appearing transparent or grey during rewind:** the game initially displays a fading stand-in and hides the real vehicle (visibility module 30) until the fade completes, which runs very slowly in slow motion. The fade is now completed immediately during a rewind (`onStandInFade`, `0xA9A070`).
- **Recreated vehicles missing headlights at night** (verified in-game: 29/29 with lights on, 0/19 before): the game finishes initializing a newly spawned vehicle one frame after creation; swapping its parts before that left it permanently without headlights. The mod now waits for lights to be ready (`world::hasLights` wait loop in `world::dress`). Headlight state is also recorded, restored during rewind, and handed back to the game on release.
- **Recreated vehicles standing still or empty on the road after rewind:**
  - Replaced GTA V's driving style bitmask (`786603`) with GTA VI's native `TASK_VEHICLE_DRIVE_WANDER` default (`0x104083`), which avoids setting pathfinder node-filter flags that stalled recreated drivers.
  - Matched `makeDrivers` to `makeCars` (4 fibers each), removed the `kEarly` cutoff that skipped drivers for already-spawned cars, skipped driverless moving cars on release, placed cars spawned late above ground before thawing, and set handbrake off, engine on, seat, and `SET_VEHICLE_FORWARD_SPEED` before starting the drive task.
- **Delayed car explosions (~15 s after rewinding an explosion/sticky bomb) & missing wheels:**
  - `STOP_ENTITY_FIRE` was called with `p1 = FALSE` (skipping vehicle fire cleanup `0xf96b70` and `CFire` flag `0x80000`) and only before deferred `SET_VEHICLE_FIXED` committed. It now runs with `(TRUE, TRUE)` on every vehicle repair and again on release alongside petrol-tank/body/engine health checks and local fire clearing.
  - Projectiles held by a ped are ignored until released from the ped's hand (including close-range sticky bombs that stick to a vehicle on the same frame) and detached cleanly when rewinding before impact or deleting.
  - Disabled wheel break-off on tracked vehicles (`SET_VEHICLE_WHEELS_CAN_BREAK`) so explosions no longer permanently strip wheels across a rewind.
- **Pedestrians reacting after rewind:** newcomers spawning during a rewind are blocked from non-temporary events until release and cleared of reaction tasks.
- **Traffic cars slamming on their brakes or swerving after rewinding a crash/cut-off:** vehicle crash-brake (`0x233`), post-impact stop (`0x23c`), swerve temp-actions, and driving missions live in `CVehicleIntelligence`'s own task trees (`T0` at `+0x78` and `T3` at `+0x90`), separate from the ped's `0x7b` task. Rewind now records and restores each vehicle's `T0` driving mission (`0x12129F0`), clears post-impact `T3` overrides (`0x3797B0`), resets stale brake/handbrake/steer controls (`0x56B8E60`), and restores forward road speed cleanly without duplicating the driver's ped task into script slot 3.
- **Drivers still in road rage after rewinding the crash that made them angry:** the game keeps a quarrel with the player apart from the ped's tasks, so clearing the tasks alone let a man go on fighting. Rewind now records who was in a quarrel, and on release ends those that had not begun yet. Checked in game: a man fighting the player stops and leaves once his quarrel is ended this way; 14 people angered over 10 rewinds, none still angry 8 s later (their quarrels had already lapsed during those rewinds). Not reproduced: a driver chasing the player after a rewind.
- **Controller: LB + RB instead of L3 + R3**, which is also the special ability. The two must be pressed together, so changing pages in the weapon wheel does not rewind. The weapon in hand, or empty hands, is what you had before pressing: the game takes the first instant for a tap on LB.
- **A person hit just after a rewind could be as hard as concrete.** Let go in the middle of someone's fall, the mod plays the rest of it with the body held in place, and a car stopped dead on it. The car now passes, and the body is let go before the car comes back on it.
- **Sandevistan vehicle copies reduced to wheels only** (seen in-game with a taxi, day and night): a taxi is a civilian sedan with a different body part, which the game refuses to render on a civilian-spawned car. The mod now keeps the original body (first part in the list) and swaps all remaining parts. This defect had existed since v0.7.8. The same function (`world::dress`) is used for recreated traffic vehicles.
- Four vehicles recreated at a time instead of two. Removed `showWhole`, per-frame player-bone debug polling (`poses::watch`), and temporary diagnostic instrumentation from v0.8.4 through v0.8.6.

### Added
- **Bilingual repository & configuration:** English default documentation (`README.md`, `CHANGELOG.md`) with French translations (`README.fr.md`, `CHANGELOG.fr.md`); `Rewind-effet.txt` now accepts both English and French keys/values and resets to defaults when deleted.

### Optimizations
- **FPS during rewind** (🧪 single A/B test: ~29 ms/frame vs. 33 ms before, worst frame 30 ms vs. 38 ms): vehicles and pedestrians updated every 2nd frame beyond 80 m and every 3rd frame beyond 130 m; stationary pedestrians updated every 8th frame; everything is restored accurately on release. Night drive: ~30 ms/frame driving, 30–41 ms during rewind.
- **Hitch when starting a rewind:** damage for every vehicle was read twice in the same frame. Now read once, and for distant entities (> 80 m) seen within the last second, only position, orientation, and death state are read.

### Verification / Measurements
- Highway, full 15 s rewind: 100/100 recreated vehicles, then 15/15; fully opaque and painted in in-game captures.
- Explosion near pedestrians undone: 0/39 react 2 s later.
- Rewind start: 117 ms before, 8–42 ms after at the same spot; 46 ms in a car.

### Known issues & limitations
- Every native resolves entities behind a counter shared across all game threads (`0x4372D0`): 1 µs normally, or 6 µs in a heavy frame. Holding the native lock does not change this (tested and removed).
- During rewind, a single frame can still take up to 43 ms of mod CPU time.
- 1 to 4 recreated vehicles lost per rewind.

---

## v0.8.6 — 2026-12-26
**Status:** 🚧 In progress (8/8 tests, diagnostics still active, not yet verified in-game)

### Fixed
- **"Semi-transparent" vehicles:** v0.8.5 captures showed an opaque vehicle (alpha 255) with missing paint, flat grey even on the windows—its textures arrived too late. Queued vehicles are now staged beneath the player (40 m underground) instead of far away, and their high-detail model is requested 4 s before they appear (`REQUEST_VEHICLE_HIGH_DETAIL_MODEL`, `SET_FORCE_HD_VEHICLE`).
- Removed `showWhole` (v0.8.4) as it had no effect.

---

## v0.8.5 — 2026-12-26
**Status:** 🚧 In progress (8/8 tests, diagnostic build, not yet verified in-game)

### Fixed
- **Empty road after a long rewind:** vehicles passed by the rewind are no longer deleted unless another vehicle is waiting for their slot, and stay owned by the mod up to 700 m. Vehicles spawned later more than 200 m away from the player are also kept.

### Known issues & limitations
- v0.8.4 did not fix the semi-transparency (observed in-game). The `+0x90` fade advances per frame rather than with the game clock, so it was not the root cause. Temporary diagnostics (screenshots and vehicle state dump via `fadePictures`) added to isolate the cause, to be removed afterward.

---

## v0.8.4 — 2026-12-26
**Status:** 🧪 Built offline (8/8 tests), not yet verified in-game

### Fixed
- **Semi-transparent vehicles near the end of a long rewind:** the game fades in newly created vehicles on its own clock, which runs 10× slower during rewind. Vehicles recreated shortly before coming into view were still mid-fade and turned solid on release (observed in-game in v0.8.3). `world::showWhole` forces them fully visible immediately, matching the game's own path.
- Undone explosions are suppressed for 0.4 s after release rather than just once.

### Verification / Measurements
- v0.8.3 in-game: 149/180 vehicles recreated, 61/61 still present 2 s later, 273 intruders removed, 758/1850 handles used.
- Ped panicking after an undone explosion (observed once in-game, v0.8.2 or earlier): cause unproven. The log now lists peds reacting 2 s after release despite having been calm (`2 s after, ped`).

---

## v0.8.3 — 2026-12-26
**Status:** 🧪 Built offline (8/8 tests), not yet verified in-game

### Fixed
- **Vehicles driven through or half-transparent near the end of a long rewind (likely cause):** the game kept spawning cars during rewind (292 measured), the mod hid them while holding a handle for each, and eventually ran out of handles and stopped seeing subsequent vehicles. They are now deleted, and the game is asked not to spawn new traffic during rewind.
- Vehicles spawned after the player had passed are also deleted.
- **Vehicles launching into the air (likely cause):** two cars overlapping on release. Recreated vehicles no longer appear ahead of their timestamp, and yield their spot if another vehicle is already within 2 m.

### Verification / Measurements
- v0.8.2 in-game: 143/143 vehicles recreated, 14/14 drivers, and 79/79 still present 2 s later.
- The log now reports removed vehicle count and used handles (`handles`).

---

## v0.8.2 — 2026-12-26
**Status:** 🧪 Built offline (8/8 tests), not yet verified in-game

### Fixed
- **NPCs reacting to events that never happened** (swerving, dodging):
  - when the stored behavior limit was reached (395–400 out of 400 in the city), reactions were not cleared at all. They are now cleared, and the limit is raised to 600;
  - NPCs ignore world events during rewind and for 0.4 s afterward;
  - drivers within 80 m restart their driving task fresh, since swerve maneuvers are embedded in the active task.
- **Recreated vehicles vanishing on release:** they stay owned by the mod while within 180 m so the game cannot despawn them.

### Known issues & limitations
- v0.8.1 did not fix half-transparent vehicles near the end of a long rewind (observed in-game). Cause unproven. Added log lines (`2 s after, of the cars close by` and `lost in the rewind`) to track it down.

---

## v0.8.1 — 2026-12-26
**Status:** 🧪 Built offline (8/8 tests), not yet verified in-game

### Fixed
- **Transparent vehicles and floating drivers:** hiding a vehicle made it fade out, 10× too slowly during rewind. It is now moved underground immediately along with its occupants, and moved back into place if it should remain.
- Recreated vehicles are forced opaque immediately on creation (effect to be confirmed in-game).

### Optimizations
- Recreate two vehicles at a time instead of one. Measured with v0.8.0: 45/83 in 11 s, and 3 drivers.

---

## v0.8.0 — 2026-12-26
**Status:** 🧪 Built offline (8/8 tests), not yet verified in-game

### Added
- **Vehicles despawned by the game come back**, on top of standard rewind: vehicles that passed within 120 m of the player are recreated during rewind with the same model and parts (paint, wheels, etc.) and follow their recorded path with a driver.
- Up to 70 at a time (the game allows a script 98): vehicles passed by the rewind free their slot for the next ones.
- On release, they are handed back to the game at their recorded speed; their recorded history is kept for the next rewind.

### Known issues & limitations
- Drivers use the right model, though not necessarily the same clothes. They pick turns randomly at intersections rather than their exact original destination. No passengers.
- Damage on a despawned vehicle is not restored.
- Near the game's vehicle cap, vehicles spawned during rewind are removed instead of hidden.
- Log: `Rewind: cars made again: X of Y`.

---

## v0.7.11 — 2026-12-26
**Status:** 🧪 Built offline (8/8 tests), not yet verified in-game

### Fixed
- **Player's car clipping through stationary traffic:** vehicles the game placed on the road after the player passed are now hidden as soon as the rewind moves past their spawn time (previously only within 6 m).
- Vehicles never recorded (spawned during rewind or arriving from > 200 m) are hidden too (`hideStrangers`).
- On release, those within 100 m of the player are removed and the rest become visible again.

### Known issues & limitations
- Measured with v0.7.10 during 15 s of high-speed driving: 349 of 689 recorded vehicles had been despawned by the game. Since they do not come back here, the road ends up emptier.
- Pedestrians spawned afterward are not hidden.

---

## v0.7.10 — 2026-12-26
**Status:** 🧪 Built offline (8/8 tests), not yet verified in-game

### Fixed
- **Distant cars while driving fast:** a car that left the 200 m recording radius now rewinds smoothly from its current location instead of driving freely and snapping to its last known position.
- Movement over 30 m between two samples is no longer mistaken for a teleport if a vehicle could plausibly cover it (up to 90 m/s).

### Known issues & limitations
- Outside recording range, the return path is a straight line, so a distant car can cut across corners.
- Cars despawned by the game in the meantime do not come back. Their count is logged in `Rewind: start took`.

---

## v0.7.9 — 2026-12-26
**Status:** ✅ Tested in-game (Ocean Beach, crowds and grenades, 4 rewinds without issues), 8/8 tests

### Optimizations
- **Instant rewind start:** exploded projectiles (up to 8) are recreated during rewind by a separate script (`makeGhosts`). Previously, rewind waited several frames per object while the world kept moving, then snapped backward.

### Fixed
- In crowds, distant pedestrians and vehicles no longer snap to their last recorded position: they are sampled once right at rewind start (`lookOnceMore`).
- Crowds: time budget for distant entities raised from 0.3 to 1 ms per frame. Measured on Dec 26 with the previous version: 342–448 out of ~900 pedestrians and vehicles had gone unread for over 1 s (`missed` in the log), guaranteeing visible snaps.
- Time spent preparing the rewind is no longer subtracted from the recording.

### Verification / Measurements
- New log line: `Rewind: start took ... ms`, breaking down the duration of each step.
- Dec 26 test: start in 46–88 ms (final sample 20–42 ms, list build 25–40 ms), 17/17 projectiles recreated, 106–229 entities unread for 1 s (down from 227–448 in another location). Further optimization of both steps remains possible.

---

## v0.7.8 — 2026-12-25
**Status:** 🚧 In progress (vehicle copies and colors confirmed in-game; free camera built offline, 8/8 tests)

### Added
- **Sandevistan in vehicles:** up to 6 holographic copies of the driven vehicle (same model, parts, wheels, and doors as at that instant) with the driver inside. The real vehicle and its passengers keep their natural colors.
- Spacing between copies scales with vehicle length and speed; copies last 1.5× `duree`.

### Fixed
- Uncolored vehicle copies when rewind puts the player back inside a car (jumping out while moving): the rewind camera did not share the game camera's near plane (fix confirmed in-game), skewing all depth calculations. It is now synced and read every frame. The effect also tracks this camera without lag (up to 1.84 m drift measured previously), and copies start at the same time as the color wave. Logged as `Rewind: effect, ...`.
- **Free camera all the way through:** when rewind transitions the player into or out of a vehicle, the camera is no longer played back; it keeps the player's viewing angle and orbits with the right stick without clipping into walls or the ground. On keyboard and mouse, the angle stays locked from that point on.

### Known issues & limitations
- Copies are staged one by one after 2 s in the vehicle, so rewinding right after getting in shows fewer copies.
- No copies for trains. Copies do not reflect vehicle damage.
- Still to verify in-game: windows, copy fade, FPS cost, hitches while staging copies, motorcycles.

---

## v0.7.7 — 2026-12-25
**Status:** ✅ Tested in-game (Lucia on foot, at night, `edgerunners`, `rouge`, and `rgb` styles; 8/8 offline tests)

### Added
- **Entry and exit color wave:** the tint expands outward from the player across the ground, walls, and sky, then contracts back on release (~0.7 s).
- **Holographic copies:** translucent body with glowing rim and soft halo instead of flat opaque fills.

### Fixed
- Readable environment: color grading preserves brightness and part of the real colors instead of near-black green.
- Copies fade smoothly in and out (the fade-in partially hides hair and clothing settling into place).
- Held weapons keep their natural colors.

### Optimizations
- Shaders are compiled at mod load instead of on the first rewind.

### Known issues & limitations
- Nearly faded copies briefly show a fine dot dithering pattern.
- Cost: ~46–50 FPS during rewind with the effect enabled vs. 50–51 FPS without.
- Not tested in this version: daylight, inside vehicles, Jason, dense crowds right next to the player (a pedestrian pressed against the player can keep their natural colors).

---

## v0.7.6 — 2026-12-25
**Status:** ✅ Tested in-game (Lucia on foot and seated in a car, DLSS Frame Generation off and 4×; 8/8 offline tests)

### Fixed
- **Sandevistan — pixel-accurate masking (`effect.cpp`):** the halo around the player is gone.
  - Silhouettes come from the game's stencil buffer (`0x41` body/clothing, `0x45` hair); depth and bones are only used to identify who owns each pixel (player, copy, or bystander).
  - Copies are properly occluded by foreground geometry.
  - The effect renders onto the finished game image before frame generation and before the HUD: no more offset at 4× Frame Generation, and the minimap keeps its true colors.
  - Inside a vehicle, the player seen through the windows keeps their natural colors.

### Optimizations
- Ownership lookup runs at the game's internal resolution (1280×720 in testing) and only on character pixels. Depth is read in place without copying.
- Removed the `retard` setting (no longer needed; ignored if still present in the config file).

### Known issues & limitations
- Newly spawned copies can briefly show stretched pants/hair or simplified hair.
- Weapons or items held in hand are tinted like the background.
- If VODKA's color filter or denoiser is enabled, the effect might not display (untested).
- Untested: Jason, output display scaled differently from the window, other GPUs. Standalone shader cost not yet measured.

---

## v0.7.5 — 2026-12-25
**Status:** 🚧 In progress (cloth/jeans, Molotov burns, and Sandevistan prototype verified in-game; remaining items built offline; 8/8 offline tests)

### Added
- **Sandevistan visual effect — prototype (`effect.h`, `effect.cpp`, `effect_test.cpp`, `plugin.cpp`) — ✅ verified in-game:**
  - While rewinding on foot, copies of the player (same model and outfit) stay frozen in previous poses and fade out over time, colored by a D3D12 shader (`presentRegister`) with a customizable gradient (blue → cyan → green by default) and background tint.
  - `Rewind-effet.txt` config file reloaded on every rewind (no mod reload needed): `effet` (`sandevistan`, `basique`, `aucun`), `style` (`edgerunners`, `rouge`, `rgb`), custom hex colors (`fond`, `copie_debut`, `copie_milieu`, `copie_fin`), `force_fond`, `nombre_copies` (0–16), `ecart`, `duree`, `retard` (`-4` to `11`).
  - Isolated in `src/effect.*` without changing rewind logic. Player mask is skipped in vehicles (background tint only).
- **Camera, health, and screen effects (`plugin.cpp`, `world.cpp`, `timeline.h`, tests added) — 🧪 built offline:**
  - View is recorded every frame: if rewind puts the player into or out of a vehicle, the camera switches to the view from that moment (until then, the camera stays free).
  - Player health is restored continuously during rewind; screen post-effects (`ANIMPOSTFX`) triggered after the current timestamp are stopped on the fly.

### Fixed
- **Deforming pants / simulated cloth (`poses.cpp`, `poses.h`, `poses_test.cpp`) — ✅ verified in-game (player running and jumping):**
  - During rewind, simulated cloth read the local pose the game had just overwritten (standing idle) and stepped at slow-motion time (`0.1×`). The mod now builds its own rewound skeleton copy (`posed()`) and feeds real time to the cloth solver (`clothTime`).
  - Bone-by-bone remapping when a row is missing instead of leaving an entire part on live animation.
- **Lingering Molotov scorch mark and glow (`world.cpp`, `particles.cpp`, `plugin.cpp`, `timeline.h`, tests added) — ✅ verified in-game:**
  - Ground burn marks from Molotovs or explosions live in a dedicated engine registry (`0xAB4E8A0`) that `REMOVE_DECALS_IN_RANGE` does not clear: `watchBurns`/`undoBurns` remove marks created after the shown timestamp while preserving older ones.
  - Standard ground decals (blood, bullet impacts) created after the shown timestamp are removed by age (`undoMarks`).
  - Immediate removal of undone fire effects (`Effect::undone`) so an orange glow no longer lingers 15 s after rewind.
- **Stability: two crash guards (`world.cpp`, `timeline.h`, tests added) — 🧪 built offline:**
  - Guard in cloth simulation (`+0x5068E66`) when a vertex contains NaN (`bad cloth points`).
  - Guard in audio spatialization (`+0x1B65D`) when a sound has a zero/invalid direction (`sounds from nowhere`).
- **Held items & police (`world.cpp`, `plugin.cpp`, `timeline.h`, test added) — 🧪 built offline:**
  - Items dropped by pedestrians return to the right hand bone and secondary reactions are cleared.
  - Wanted level capped at 0 for 1 s after rewinding to a clean timestamp to suppress late crime reports.

### Known issues & limitations
- **Sandevistan — coarse masking:** current cutout relies on 15 bone capsules (`kLimbs`), leaving an untinted background halo around the player and drawing copy colors in front of walls/obstacles. Planned upgrade to pixel-accurate masking in the D3D12 pass.
- **Sandevistan in vehicles / Jason:** no vehicle copies yet; untested with Jason.
- **Cloth:** verified on Lucia running and jumping; not yet tested on NPCs or vehicle ejections.

### Verification / Measurements
- `8/8` offline tests (`b.sh`, including `effect_test`, `poses_test`, `particles_test`).
- Verified in-game: running + jumping in jeans, Molotov + rewind, Sandevistan styles `edgerunners`, `rouge`, `rgb`, `basique`, and `aucun`; apply time `2.8–5.7 ms`, `0` player skeleton drift.

---

## v0.7.4 — 2026-12-24
**Status:** ✅ Tested in-game (broken road signs and traffic verified in-game; 7/7 offline tests)

### Fixed
- **Teleporting road signs (`world.cpp`, `plugin.cpp`, `timeline.h`, test added):**
  - When a sign breaks, the game leaves the detached piece in "physics-only" mode for 3 seconds (or until it moves away) before queuing it for object promotion. The mod now hooks fragment updates (`0x50225D0`), immediately flags detached pieces without an object/ticket/rejection, and enqueues their root into the game's normal queue (`0x167C10`) so they become real objects on impact with no duplicates.
  - An object is only restored intact once its first break is undone and all pieces have returned. Verified in-game: struck road signs now fly smoothly backward through the air instead of teleporting.
- **Vehicles repaired too early (`plugin.cpp`, `timeline.h`, test added):** a part detaching after impact triggered a full repair. Dents now vanish at the actual impact timestamp.
- **Vehicles and pedestrians stopping rewinding (`plugin.cpp`, `timeline.h`, test added):** objects consumed the entire recording budget. Vehicles and peds now get dedicated budget, stationary objects are polled less often, and missed entities are counted in the log.
- **Smearing clothes (`poses.cpp`, test added):** the game drives clothing from the animation frame rather than the rendered skeleton. The rewound pose is now written there as well, and into the copies the game makes. Copy layout found via Kerosene's notes.

---

## v0.7.3 — 2026-12-24
**Status:** 🧪 Built offline (7/7 offline tests; nothing from this version tested in-game yet)

### Fixed
- **Repaired cars refusing to restart (`world.cpp`, `plugin.cpp`):** the game maintains a separate list of undriveable reasons (dead engine, out of fuel, etc.) and refuses to start while any remains set. All flags are cleared before restarting, and active reasons are logged.
- **Drivers continuing to get pulled out on their own (`plugin.cpp`, `timeline.h`):** on release, their half of the animation is stopped and they are placed back behind the wheel if they were driving at that timestamp.
- **Bent signs snapping straight (`plugin.cpp`, `timeline.h`):** the recorded pose of a static object is now written directly, just like vehicles. Fast-spinning objects also interpolate through intermediate poses instead of jumping.
- **Stretching clothes (`poses.cpp`, test added):** any piece missing from the recording now follows the nearest body bone instead of lagging behind.

---

## v0.7.2 — 2026-12-24
**Status:** ✅ Tested in-game (grenades and type 2 & 3 explosions, eight simultaneous explosions; 7/7 offline tests)

### Added
- **Reversed explosion sparks and debris (`particles.cpp`, test added):** the GPU simulated these independently with no way to rewind them. A single byte in their rule selects GPU vs. CPU simulation: explosion debris, sparks, and embers are switched to the CPU path, where they are recorded like smoke. Visual comparison via screenshots: identical.
- **Reversed explosion lighting and illuminated fog (`particles.cpp`):** these are particle sub-behaviors skipped during rewind. The mod now runs them with `dt = 0`, matching the game's pause behavior.

### Known issues & limitations
- Other GPU particle clouds (some flames, rain, insects, impact chips) still run forward.
- One grenade uses ~1,200 of the 5,952 CPU particles (up from 200). Eight simultaneous explosions fill the pool, though that was already true before (5,888 vs. 5,863).

---

## v0.7.1 — 2026-12-24
**Status:** 🧪 Released (stalled engines and broken objects verified in-game; 7/7 offline tests)

### Fixed
- **✅ Tested in-game — engine stalled after undoing a heavy crash (`world.cpp`, `plugin.cpp`, `timeline.h`):**
  - Cause: a punctured fuel tank drains dry, and the game's vehicle repair does not refill fuel; a heavily damaged engine is also flagged "out of service". Either way, the game silently refuses to start.
  - The flag is cleared and prior fuel restored right before starting. For 1.5 s after release, a stalling engine is restarted.
  - Verified: destroyed tank (previously left the car dead), followed by several real crashes including a rollover—engine running, health 1.00, zero stalls.
- **✅ Tested in-game — mod crash on release (`explosions.cpp`, test added):** an explosion already freed by the game during rewind was still being modified. The unit test fails on the old code and passes on the new; zero faults across subsequent rewinds.
- **✅ Tested in-game — broken or bent props failing to restore (`world.cpp`, `plugin.cpp`, `timeline.h`):**
  - Props replaced by fragments (benches): hidden by the game for a reason `SET_ENTITY_VISIBLE` does not clear. All active hide flags are now cleared.
  - Signs and fences: breaking shortens the fragment list without setting a broken flag. A shorter list now counts as broken.
  - Bent props (utility boxes, small bollards): nothing is missing, only bones rotated. Now compared against their rest pose.
  - Props entering mod memory right before impact: treated as pre-existing so they still get repaired.
  - Verified on before / impact / after captures: bench, STOP sign, two fence panels, utility box, and bollards. No conclusive evidence yet for the phone booth.
- **🧪 Built offline (7/7 tests), NOT yet tested in-game — props, fragments, and signs failing to restore or sinking into the ground (`world.h`, `world.cpp`, `timeline.h`, `plugin.cpp`, `test.cpp`):**
  - **Pre-impact rotation recorded (`world::movedObjects`, `eulerFromMatrix`):** previously only pre-impact position was saved while rotation was copied *after* impact, putting posts, signs, and bins back tilted or lying in the ground. Detection also triggers on pure tilt (`>= ~1.1°`) even if the base moved less than 2 cm.
  - **Per-frame object polling (up from 10 Hz) + dedicated pass before peds/vehicles + 80 m radius:** world props converted or broken on the first impact frame are no longer missed between polls or starved by the 1 ms budget in crowds.
  - **Broken fragments linked directly to their parent via the engine (`CObject+0x101 & 0x40`, `CObjectECS_C0A+0x27C`, `0x4DE7C70`):** no more guessing debris ownership; every torn piece (sign, fence, bumper, wheel, etc.) knows its exact parent. Even a stationary sign base is tracked as intact before breaking, and broken static `CBuilding` entities are repaired via `0x2BF83F0`.
  - **True broken-piece counting (`fragCacheEntry+0x180`) + skeleton reset (`0x51E6CF0` -> `0x12F6B30`) + fragmented object poses:** partial breaks ("part of a sign") are caught on the first missing group, repair resets both pieces and bones to rest, and bent signs/barriers unbend backward.
- **🧪 Built offline, NOT yet tested in-game — tracking and restoring all state changes (`plugin.cpp`, `world.cpp`, `timeline.h`):**
  - Props: an object that was stationary at the target timestamp stays asleep on release (previously the mod woke it and it toppled over). Broken props are repaired (`FIX_OBJECT_FRAGMENT`) and their debris removed, matching vehicles.
  - Props on a 2nd consecutive rewind: the pre-first-rewind position was reused as the baseline; it is now cleared.
  - Doors: restored every frame during rewind rather than only on release, unlocked first.
  - Engine, siren, alarm, locks: unified into a single table (`kSwitch`), one row per toggle.
  - Angular velocity restored to vehicles and props released mid-motion.
  - `SET_VEHICLE_UNDRIVEABLE` faulted on vehicles lacking that component (3 times on Dec 24, then disabled by ViceHook): now guarded before calling.
  - Test harness: `mark` / `compare` also check all props, engines, doors, locks, and sirens.
- **NPCs and vehicles resuming their actions (`tasks.cpp`, `plugin.cpp`):** the mod keeps a copy of each NPC's real task (driving, chasing, walking, etc.) and restores it on release if it changed. A passenger already exiting a moving car also resumes their prior action.
- **Wanted stars (`plugin.cpp`):** wanted level rewinds live and is held for 1.5 s after release.
- **Police memory restored (`police.cpp`):** police records (outfit, face, car, zone, red-star level, remaining timer) are sampled 4×/s and restored during rewind. A cleared alert is recreated. Record layout adapted from Kerosene (MIT).
- **Clothing restored (`clothes.cpp`):** worn items (including hair and bags) and wardrobe state are recorded on change and restored. Method adapted from Kerosene (MIT).
- **Focus mode (`plugin.cpp`):** pressing L3 + R3 simultaneously in a vehicle occasionally triggered focus mode; it is now cancelled immediately.
- **Overlapping vehicles (`plugin.cpp`):** a vehicle spawned after the rewind target timestamp is deleted along with its occupants and cargo if another vehicle occupies its spot.
- **Undone panic (`plugin.cpp`):** reports from an undone explosion are cleared so bystanders stop fleeing.
- **Vehicles (`plugin.cpp`):** any vehicle that fails to resume its speed on release gets a 0.15 s push.
- **Vehicle doors (`plugin.cpp`, `timeline.h`):** open angles of all 6 doors are recorded and restored on release.
- **Vehicle cargo (`world.cpp`, `plugin.cpp`, `timeline.h`):** detached cargo objects reattach to their exact mount point.
- **Audio crackling (`audio.cpp`):** the game uses the same copy function for intermediate mix inputs; the mod was mixing both into its buffer and playing chunks of each. It now hooks only the final output.

### In-game measurements
- Cops who had exited their cruiser: put back inside, stay seated, and drive off (`0 -> 12.9 m/s` after ~2 s).
- After an explosion: 23/24 people and vehicles resume immediately, the last one after ~3 s.
- Three consecutive rewinds: 0/24 drivers exit their vehicles.
- Police, 8 scenarios, records compared byte-for-byte before/after and stars verified on screen: none → 3 stars; 2 → 5; red stars → 3; car recognized then forgotten; car + outfit swap; alert cleared; evaded; alert ended at 2 stars.
- Chase with live cops: continues for 12 s after release.
- Outfit: 11 pieces changed, 0 differences after rewind, verified on screen.
- Traffic: zero new vehicle stackups across 6 rewinds, 11 cars cleaned up.
- Giant peach prop: blown off its pickup truck, returned attached, truck repaired, still intact over a minute later.

### Known issues & limitations
- In 1 out of 4 runs, the "car and outfit" case ended at 3 stars instead of 2 when checked 3 s after release—likely due to cops right on scene. At release itself, identical 3/3 times.
- Natural wanted cooldown (3 → 2 stars over time) was not tested.
- Outfit changes were driven by the test harness rather than an actual wardrobe or shop.
- A vehicle that had not spawned yet whose spot is empty stays at its arrival point.
- Once, a semi-truck driver exited after release; not reproduced since.
- Doors: the log reports 1–2 restored on traffic, not yet visually verified.
- **Audio crackling during rewind:** fix applied above; the triggering condition (a 2nd active audio source) has not recurred since. A reference sound played by another application came through the Windows mixer cleanly; still needs checking with other audio output devices or a browser active alongside the game.
- Mission NPCs do not get tasks restored, nor do animals (doing so freezes them).

---

## v0.7.0 — 2026-12-24
**Status:** 🚧 In progress (wheels, explosions, and grenade return: ✅ tested in-game; NPC bumpers, reversed audio, criminal profile, parachutes, bikes/motorcycles: not yet verified in-game)

### Added & Fixed
- **Full reversed animations even when swapping held weapons/props (`timeline.h`, `poses.cpp`, `poses_test.cpp`):**
  - Remapping is now done **part by part** (`PartRef`: part pointer + bone range): when a grenade, weapon, or prop attaches or detaches (which changed `partsHash` and rejected Lucia's entire pose as `other`), every intact part (notably `Part 0` body/arms/head and `Part 3` hair) keeps replaying 100% backward with zero texture stretching.
- **Vehicle wheels (left/right steering + backward wheel spin + suspension) (`poses.h`, `poses.cpp`, `world.h`, `world.cpp`, `timeline.h`, `plugin.cpp`):**
  - **Root cause:** the game entity-lookup function used previously (`0x526E340`) only knows pedestrians, so no vehicle ever had its wheels or bones recorded. Replaced with `0x4372D0` (all entities), including trains.
  - The game overwrites wheel bones after the rest (`0x4E2A0D0`): poses are now re-applied right after (`onWheels`). Real steering lives in the bones; the old `steer`/`susp` fields were always 0 and have been removed.
  - The player's vehicle is sampled every frame (at 20 Hz, wheels spin too fast). One unreadable bone no longer causes the entire pose to be rejected.
- **Full NPC vehicle repair (bumpers / detached parts) (`timeline.h`, `world.cpp`, `plugin.cpp`):**
  - Track `GET_VEHICLE_NUM_OF_BROKEN_OFF_PARTS` and `GET_VEHICLE_NUM_OF_BROKEN_LOOSEN_PARTS` on every sample (damage poll interval lowered to `0.25 s`, handle allocation doubled to `24/call`): a torn-off bumper or hood immediately triggers `SET_VEHICLE_FIXED` even if `body` stays at `1.00`.
- **No duplicate car debris after an explosion (`plugin.cpp`, `world.cpp`, `timeline.h`):**
  - **Cause:** torn-off pieces were treated as pre-existing props and left sitting next to the repaired car (up to 28 parts and wheels for two cars).
  - Any object spawned within 10 m of a car as it loses a part or explodes is now tagged as debris of that car: it flies back toward the car, disappears when the car is repaired, and is deleted on release. World props are untouched.
  - `DELETE_ENTITY` was a no-op because the game only lets scripts delete mission-owned entities (`SET_ENTITY_AS_MISSION_ENTITY` first). Same fix applied to projectiles.
- **Repaired cars no longer catch fire again (`plugin.cpp`):** fire left by an undone explosion is extinguished within 15 m; previously it could kill the car again seconds later.
- **Loose parts:** `GET_VEHICLE_NUM_OF_BROKEN_LOOSEN_PARTS` is `1` on an intact car and drops afterward; it had been read backward.
- **Always-visible explosions & removal of orange line on grenades (`particles.cpp`, `plugin.cpp`):**
  - **Root cause:** rewinding restarted effects the game had already stopped (exhausts, tires) and nothing stopped them afterward, filling the pool to 512/512 until no new explosion could spawn. They are now stopped again at the right time.
  - Pool usage is read from the real game table, keeping **64 slots** free.
  - Removed the 2D orange `drawLine` overlay on top of 3D grenades/Molotovs/rockets when their 3D model is present.
- **Full reversed game audio (`audio.h`, `audio.cpp`, `audio_test.cpp`):**
  - Direct hook on the game audio engine's PCM channel copier (`0x5267620`, called right before `ISpatialAudioObjectRenderStream::EndUpdatingAudioObjects` across up to 12 float32 48 kHz channels)—works across all setups (stereo, 5.1, 7.1/8ch, Spatial Audio, and VODKA fallback, with no COM/WASAPI dependency), using a 16 s ring buffer per channel and 5 ms anti-click crossfades.
- **Criminal Profile (Professional / Hardened / Violent / Psychopath / Irredeemable), Relationship & Police Heat (`stats.h`, `stats.cpp`, `stats_test.cpp`):**
  - Stat write log (`SetInt` `0x330CC10`, `IncInt` `0x330C9C0`, `SetFloat` `0x330CD20`, `IncFloat` `0x330CAE0`) rolled back in reverse order on release, paired with snapshot/rollback of `relationship.value`, `police.heat_tier`, and behavior score tables at `0xA94B7A8 -> +0x140`.
- **Parachutes, bicycles & motorcycles (`timeline.h`, `plugin.cpp`):**
  - `GET_PED_PARACHUTE_STATE` and `IS_PED_IN_PARACHUTE_FREE_FALL` restricted to the player (avoids faulting on NPCs/animals without a parachute component): prevents bogus mid-air fall replays (`keepFalls`), reopens the canopy when rewinding into open-chute flight, or cancels an early pull when rewinding into freefall; bike/motorcycle handlebars and wheels tracked natively.

### Verification / Measurements
- MSVC Release build (`/W4 /WX`): **0 errors, 0 warnings**.
- Offline tests (`ctest`): **7/7 passed** (`timeline`, `rewind_world`, `particles`, `poses`, `explosions`, `audio`, `stats`).
- In-game wheels: `wheels 0` -> `wheels 423`; front wheel bones spin and steer left/right during rewind.
- In-game grenade: explosion visible, then smoke -> fire -> gone in reverse; arm catches the grenade back, ammo `3 -> 4`.
- In-game two exploded cars: 28 parts and wheels -> 0 after rewind, cars still intact 21 s later. Traffic car: 6 -> 0. Released before explosion: wrecks and debris stay.
- In-game effects: 66–96 out of 512 after 8 back-to-back rewinds (previously 512/512).

### Known issues & limitations
- Mid-air grenade deletion uses the same fix as car debris, not yet re-verified in-game (no controller connected during that check).
- GPU-simulated sparks do not reverse: rewinding right as an explosion goes off lets them finish traveling forward.

---

## v0.6.1 — 2026-12-24
**Status:** ✅ Tested in-game (`2/2` and `3/3 ghosts` clean, 0 crashes; animation/wheel/bumper follow-ups folded into `v0.7.0`)

### Fixed
- **Removed giant stretched ribbon on projectiles / bullets (`plugin.cpp`):** ViceHook's `drawLine()` expects width as a **fraction of window height** (`0.002f` ≈ 2 px at 1080p), not pixels; passing `2.5f` / `4.0f` drew a 250%–400% screen-height diagonal band over the 3D grenade. Changed to `0.0020f` (projectile trail) and `0.0040f` / `0.0018f` (bullets), with tighter screen clipping (`[-0.05..1.05]`), distance bounds (`0.03..25 m`), and minimum display window (`0.15 s`) for very short trajectories.
- **100% bullet capture (`world.h`, `world.cpp`, `plugin.cpp`):** added `CBullet::~CBullet` hook (`0x1206FC0`) recording each bullet's segment right before destruction (short-range/instant-hit shots previously spawned and died within one frame before the script tick, yielding `0 bullets` in `v0.6.0`).
- **Lucia's hair and secondary bones/scales (`timeline.h`, `poses.cpp`, `poses_test.cpp`):**
  - Save and restore each bone's **scale** (Lucia has 339 bones with `scale != 1.0`, including all 43 Part 3 head/hair bones at `scale = 1.05`) plus **local transforms** (`*skeleton + 0`) alongside object-space transforms (`rows`).
  - Added post-pass hook (`0x4EECDC0`) immediately after `0x4DA5740` to re-apply the held pose if secondary hair/expression controllers overwrite the skeleton after the main pass.
  - Anti-corruption validation (`validRow`) when reading bones (`NaN`/inf, unnormalized quaternion, bogus offset).
- **Flying birds no longer drop to the ground (`timeline.h`, `plugin.cpp`):** detected via `_GET_IS_BIRD` + height above ground (`> 0.7 m`). Flying birds skip fall/ragdoll logic, keep their tasks during rewind, and receive an upward lift impulse + `TASK_FLY_TO_COORD` along their flight heading on release.

### Verification / Measurements
- MSVC Release build (`/W4 /WX`): **0 errors, 0 warnings**.
- Offline tests (`ctest`): **5/5 passed** (including `poses_test` verifying `scale`, `locals`, and re-application after `kPostPass`).

---

## v0.6.0 — 2026-12-24
**Status:** ✅ Tested in-game (3 visual/behavioral bugs identified and fixed in `v0.6.1`)

### Added
- **Pistol / rifle bullets flying back into the barrel (`world.cpp`, `plugin.cpp`):**
  - Direct read of the engine's active bullet list (`CBulletManager` at `0x95874F8` / `0x95871D8`), recording each exact `muzzle -> impact` path (player and NPCs within 120 m).
  - During rewind: the wall/vehicle bullet decal disappears the exact moment the bullet leaves it, then a warm gold/white tracer zips back in 3D from the impact into the weapon barrel (followed by `+1` in the magazine).
- **3D visual return of grenades, Molotovs, sticky bombs, and rockets after explosion (`timeline.h`, `plugin.cpp`):**
  - Records the 64-bit model hash (`GET_ENTITY_MODEL`) of every thrown/fired projectile.
  - Even after the projectile has exploded and been destroyed by the game, the mod spawns a matching collisionless 3D prop at rewind start: as the cursor passes back through the explosion, the grenade / Molotov / rocket emerges from the collapsing fireball, spins backward along its exact trajectory with a faint trail, and enters the hand / launcher at the `+1` instant (then cleans itself up on release).

### Known issues & limitations
- **Observed in-game (Dec 24 01:34):**
  - `drawLine` called with `2.5f`/`4.0f` instead of screen fractions (`0.002f`/`0.004f`), creating a giant ribbon across the screen on returning projectiles.
  - `0 bullets (0 drawn)` in `ViceHook.log` because fast-impact bullets were destroyed before the script tick.
  - Lucia's hair occasionally detached/stretched from the skull (local transforms, scales, and post-skeleton pass `0x4EECDC0` not yet restored).
  - Flying birds dropping to the ground on release (flight task lost after unfreeze).
  - All fixed in **`v0.6.1`**.
- Ejected shell casings are not tracked separately yet.

### Verification / Measurements
- MSVC Release build (`/W4 /WX`): **0 errors, 0 warnings**; **5/5 offline tests passed**.
- **In-game measurements (`ViceHook.log`, Dec 24 01:34 session):** 0 crashes, `3–4 ghosts` created per rewind, `1 proj undone`, `0 bullets (0 drawn)`, `987–995` particles restored (`16 kept alive`), `apply 3.07–5.52 ms`.

---

## v0.5.2 — 2026-12-24
**Status:** ✅ Tested in-game (effect pool unblocked and undone projectiles confirmed)

### Fixed
- **Invisible explosions fixed (512/512 effect pool exhaustion, `particles.cpp`):** in `v0.5.1`, keeping 120–160 empty/GPU-only ambient effects (0 CPU particles) alive filled all 512 slots of the game's effect pool (`512 effects`), preventing new explosions from spawning fireballs. Now:
  - effects that produced **zero CPU particles** are never kept alive;
  - old unkept effects are pruned from `g_effects` to reflect true pressure;
  - the held cap (`dynamicHeldCap`, max 96) adapts dynamically so **at least 96 slots stay free** in the 512-slot pool for new explosions and fires.
- **Fewer spurious micro-repairs (`timeline.h`):** partial repair threshold raised from `0.1%` to `1%` (`0.01f`) to stop repeated repairs on tiny engine/fuel drift (`body 1.00 -> 1.00, old dents kept`).
- **Finite ammo on the `give` test command (`lab/lab.cpp`):** disables infinite ammo and sets **20 rounds** on the 5 explosive weapons so `+1` ammo rewind can be verified.

### Known issues & limitations
- Already-exploded projectiles and gunfire bullets did not yet have a visual return into the hand/barrel (added in `v0.6.0`).

### Verification / Measurements
- MSVC Release build (`/W4 /WX`): **0 errors, 0 warnings**; **5/5 offline tests passed**.
- **In-game measurements (`ViceHook.log`, Dec 24 01:21 session):** kept effects dropped from `160` to `16 kept alive`, `1,266–1,343` particles restored per frame, `1 proj undone` confirmed on every throw, `apply 2.76–3.04 ms`, `0` crashes.

---

## v0.5.1 — 2026-12-24
**Status:** ✅ Tested in-game (undone projectiles confirmed, but 512/512 effect pool exhaustion blocked explosion visuals — fixed in `v0.5.2`)

### Added
- **Ammo, magazine, and held weapon rewind (`plugin.cpp`):** continuous recording of the equipped weapon, total ammo per type (pistols, rifles, grenades, Molotovs, sticky bombs, rockets, etc.), and current magazine count. During rewind, ammo and magazine counters tick back up in real time, and if the last grenade/weapon was dropped or swapped, it returns to the player's hand.
- **Live tracking of projectiles in flight (`world.cpp`, `plugin.cpp`):** direct read of the game's projectile pool (`0x99AAF70`) every frame. A grenade, Molotov, or rocket still in mid-air flies backward into the hand; if rewound before the throw, it is hidden and deleted on release so it does not explode a second time.

### Fixed
- **Eliminated stretched / "smearing" textures on hit NPCs (`poses.cpp`, `timeline.h`, `plugin.cpp`):** the `v0.5.0` LOD bone remapping could overwrite only part of a skeleton (or remap after losing a hat/accessory shifted indices), leaving some bones stuck in the live pose. Remapping now requires identical model parts (`partsHash`) **and** 100% coverage of current bones (`matched == count`). NPCs also no longer skip position/rotation updates.
- **Clean release mid-fall or mid-fight (`plugin.cpp`):** forced fall continuation (`keepFalls`) now only triggers if the NPC is actually down or dead (`drop >= 0.35 m`), instead of forcing a nearly upright NPC to fall and get back up. Removed the conflict between `g_easing` and `g_falls`, lowered stand-up delay to `0.5 s`, and immediately release control if the player hits the NPC again during the transition.

### Known issues & limitations
- **512/512 effect pool saturation in-game** (`512 effects, 120–160 kept alive, 0 evicted`): empty ambient effects kept alive clogged the pool and prevented new explosions from displaying fireballs (fixed in `v0.5.2`).
- Repeated `body 1.00 -> 1.00, old dents kept` micro-repairs on minor engine/fuel fluctuations (fixed in `v0.5.2`).
- If a grenade or Molotov has **already exploded** (deleted by the game), the explosion and fire rewind and `+1` returns to hand/ammo, but the destroyed projectile mesh does not reappear in flight between explosion and hand yet.
- Pistol/rifle bullets are hitscan in the engine: magazine and ammo rewind properly, but there is no reversed bullet tracer yet.

### Verification / Measurements
- MSVC Release build (`/W4 /WX`): **0 errors, 0 warnings**; **5/5 offline tests passed**.
- **In-game measurements (`ViceHook.log`, Dec 24 01:13–01:16 session):** `1 proj undone` confirmed on 3 consecutive throws, `apply 2.85–3.59 ms`, `0` crashes; `512 effects` saturation identified and fixed in `v0.5.2`.

---

## v0.5.0 — 2026-12-24
**Status:** ✅ Tested in-game (zero crashes; 2 behavioral bugs found and addressed in `v0.5.1`)

### Fixed
- **400-handle cap removed (`world.cpp`):** direct read of the game's real handle pool (`0x98F84A0`, verified via `0xD3BB32`). The mod now allocates dynamically as long as at least 25% (minimum 128 slots) remain free, and prioritizes vehicles closest to the player instead of scanning in raw pool order.
- **Vehicle repair calibrated for GTA VI (`timeline.h`, `plugin.cpp`):** `GET/SET_VEHICLE_BODY_HEALTH`, `ENGINE_HEALTH`, and `PETROL_TANK_HEALTH` use a `0.0..1.0` scale in GTA VI (not `0..1000` as in GTA V). Minor/major hit thresholds were recalibrated (with automatic `0..1000` compatibility for the simulator), the log prints `%.2f -> %.2f`, and tracked damage state updates immediately after repair to stop repeated calls while `SET_VEHICLE_FIXED` propagates.
- **Prioritized smoke/fire effect budget (`particles.cpp`):** tracks peak CPU particle count per cloud/effect, lowers soft cap to 160 effects (out of 512), and cleanly evicts empty or older ambient effects in favor of large recent ones (explosions, Molotovs). Added null-pointer guards (`effect[+0]` and `cloud[+0x90]`).
- **Cross-LOD animation remapping (`poses.cpp`, `timeline.h`):** when a character or vehicle changes LOD, the mod now reinjects every shared bone through the model's `boneId -> row` table (cached per layout, zero per-frame allocations) instead of dropping the whole pose.
- **Guard against engine crash `0x1FD4CFE` (`explosions.cpp`):** cause identified in the game binary (`0x1FD4C30`)—when testing a non-ped entity (e.g. a vehicle) that has an attached ped with an active `0x4F01450` sub-object, the instruction at `+0x1FD4CFE` dereferences a null `rbx` (`[rbx + 0x5A1]`). A guard on `0x1FD4C30` intercepts only this exact case (without leaking locks) and counts avoided crashes (`fireGuard`).

### Optimizations
- **Distance-prioritized recording (`plugin.cpp`):** entities sorted nearest-first; priority pass at **20 Hz** (`0.05 s`) for everything within 45 m and moved props, splitting the remaining `1 ms` budget at **~8 Hz** (45–100 m) and **~3 Hz** (100–200 m). Skeleton reads (`poses::read`) disabled beyond 80 m.
- **Lighter rewind loop (`plugin.cpp`):** builds a flat `g_active` list of live entities once at rewind start (vehicles first), eliminating duplicate scans and per-frame `std::map` lookups, skipping `SET_ENTITY_COORDS`/`ROTATION` for stationary entities (< 1 cm / 0.005 rad), and directly timing apply cost (`apply X.XX ms`).

### Known issues & limitations
- **Stretched textures on hit NPCs** (overly permissive partial LOD remapping — fixed in `v0.5.1`).
- **NPCs forced to fall/get up on release** even when nearly upright (fixed in `v0.5.1`).
- **Ammo / grenades / bullets not rewound** (added in `v0.5.1`).
- **Still out of scope:** GPU sparks/debris, explosion ground light, shattered props, reversed audio.

### Verification / Measurements
- MSVC Release build (`/W4 /WX`): **0 errors, 0 warnings**; **5/5 offline tests passed**.
- **In-game measurements (`ViceHook.log`, Dec 24 00:56–01:04 session):**
  - **Stability:** 0 crashes across the entire session (explosions, driving, combat included).
  - **Handles:** passed the 400 cap cleanly (`338/1850`, `+602` total handles created).
  - **Performance:** recording `0.53–1.00 ms/frame`; rewind `apply 0.76–3.67 ms/frame` (down from up to 9 ms).
  - **Vehicle repair:** body health read and restored step by step (`0.45 -> 0.46 -> 0.54 -> 0.75 -> 0.93 -> 1.00`), `old dents kept` / `dents too` distinction active.
  - **Explosions:** `2 explosions undone` confirmed running in reverse.

---

## v0.4.0 — 2026-12-24
**Status:** ✅ Tested in-game (partial: fire/pedestrians verified; crash occurred during a Molotov test)

### Added
- True reversed playback of **fireballs and smoke**: added engine end-of-frame cloud calls (`0x50E1E20`, `0x5125A50`, `0x51259D0`) and recorded particle ID bounds (`+0x3DC` / `+0x3E4`).
- **Interrupted fall handling** (`keepFalls` / `playFalls`): releasing mid-fall lets the remainder of the recorded fall finish before the pedestrian gets back up.
- Standing/prone conversion (`standUp`) when recording ragdolls so revived pedestrians no longer sink into the ground.
- Reversed **trains** (rail speed control) and **decal cleanup** (scorch/blood marks removed as rewind passes the explosion or death timestamp) *(implemented, not yet validated in-game)*.
- Hot-reload key set to **P** (convenient for 60% keyboards).

### Fixed
- A short rewind after a death now leaves the person dead on the ground instead of instantly reviving them.
- Moving pedestrians to their standing position *before* `RESURRECT_PED`: no more peds under the map during mass tests (27, then 29 deaths).

### Known issues & limitations
- **Unresolved crash (00:19:56):** memory access at `0x5A1` in `image+0x1FD4CFE`, ~1.5 s after rewinding a Molotov. Disassembly shows a null `rbx` dereference in the attached-entity loop.
- **Pool exhaustion in normal play** (seen in `ViceHook.log`): `200/200` kept effects, `323/400` handles consumed in a few minutes, `vehicle repaired, body 1 -> 1` in a loop, and up to `2,195` poses skipped on LOD changes.
- **Not covered:** GPU sparks and debris, explosion ground light, broken props, reversed audio.
- Replayed falls (`playFalls`) follow their recorded path rigidly and do not react to collisions.

### Verification / Measurements
- 5/5 offline tests pass (`b.sh`).
- In-game: reversed fireballs and smoke confirmed, falls confirmed, mass resurrections without sinking into the ground.

---

## v0.3.0 — 2026-12-23
**Status:** ✅ Tested in-game

### Added
- **Explosions module** (`explosions.cpp`): freezes active explosions during rewind, cancels them if rewound before birth or resumes with remaining duration otherwise, and stops camera shake.
- Tracking of **moved props** (trash cans, crates, etc.) within 60 m (`world::movedObjects`).
- Automated test harness `RewindLab.asi` (`lab/lab.cpp`) driven by `RewindLab.txt`.

### Fixed
- Worked around a MinHook incompatibility on an AVX instruction (`0x4AD8D90`) that prevented the particles module from hooking the game.

### Known issues & limitations
- First in-game pass: particles were restored in memory but disappeared on screen (render step skipped — fixed in `v0.4.0`).
- Measured up to **9 ms/frame** during rewind.

---

## v0.2.0 — 2026-12-23
**Status:** 🧪 Built offline (subsequently integrated into `v0.3.0`)

### Added
- **Reversed animations** (`poses.cpp`): recording and reinjection of skeleton bones with smooth easing (`ease`) on release.
- **CPU particles** (`particles.cpp`): cloud recording and keeping finished effects alive.
- **Vehicle damage** (`repairFor`): minor vs. major hit distinction so only damage caused after the target timestamp is repaired.
- Game clock rewind, respect for mission-frozen entities, and direct pool access to capture traffic without handles (capped at 400).

### Optimizations
- Spread recording across a **1 ms/frame** budget (down from 2–4 ms in V1).
- Rewind speed changed from 1.5× to **1.0×**; **L3+R3** hold delay raised to 0.3 s.

---

## v0.1.0 — 2026-12-23
**Status:** ✅ Tested in-game

### Added
- First playable version: **15-second** history (positions, rotations, derived velocities, health, passengers, wanted level).
- Controller (**L3 + R3**) and keyboard (**Page Down**) trigger with visual overlay (bar + timer).
- Basic pedestrian resurrection and simple vehicle repair.
- Unit tests and offline simulator (`timeline_test`, `vhsim`).

### Known issues & limitations
- Unhandled traffic missed; no animations (stiff sliding); no particles or explosions; resurrected pedestrians occasionally sank into the ground.

---

## Archives

*(No archives yet — the first will be created in `docs/changelog/` once this page exceeds 30 versions.)*
