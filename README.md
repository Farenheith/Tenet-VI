# Tenet-VI — Mod de retour dans le temps pour GTA VI

Rembobine le monde du jeu en temps réel (temps × -1, caméra libre, sans vidéo enregistrée) jusqu'à **15 secondes** en arrière en maintenant **L3 + R3** à la manette Xbox (ou **Page Down** au clavier). *(Binaire produit : `Rewind.asi`.)*

> **Journal complet des versions :** voir [CHANGELOG.md](./CHANGELOG.md).

---

## Prérequis

- **Jeu :** Grand Theft Auto VI (build Xbox Series `1.0.2.1` / version `1794606036`) sous VODKA.
- **Hook :** ViceHook `0.31.0` ou plus récent.
- **Compilateur :** Visual Studio 2022 (MSVC x64) + CMake 3.21+.
- **Mode :** Solo hors ligne uniquement.

## Commandes en jeu

| Action | Manette Xbox | Clavier |
|---|---|---|
| Rembobiner (maintenir 0,3 s) | **L3 + R3** | **Page Down** |
| Recharger le mod à chaud | — | **P** *(selon `ViceHook.ini`)* |

---

## État actuel des fonctionnalités (`v0.7.4`)

> Ce tableau reflète l'état courant. L'historique détaillé et les mesures sont dans [CHANGELOG.md](./CHANGELOG.md).

| Domaine | État | Détails |
|---|---|---|
| Joueur, passants, voitures (positions / vitesses) | ✅ Fonctionne | Pool de handles dynamique, priorisation par distance, fluidité `1–5 ms`. |
| Animations (corps, lancers, cheveux, oiseaux, parachutes) | ✅ / 🚧 | Remappage part par part (animations conservées même en changeant d'arme/grenade), `locals` + `scale` + `kPostPass`, vol des oiseaux et parachutes. |
| Roues (braquage, rotation) & vélos/motos | ✅ Voitures / 🚧 deux-roues | Roues des voitures validées en jeu ; vélos et motos à vérifier. |
| Résurrection des passants & chutes (ragdoll) | ✅ Fonctionne | Arrêt propre en pleine animation au relâchement. |
| Munitions, balles & projectiles en vol / explosés | ✅ Fonctionne | Retour 3D des projectiles explosés, traînée des balles (`CBullet::~CBullet`), munitions et chargeur restaurés. |
| Fumée et feu (CPU) | ✅ Fonctionne | Explosions complètes à l'envers sans saturation du pool d'effets (512). |
| Explosions (logique, dégâts, lumière) | ✅ Fonctionne | Gel/annulation (`fireGuard`) ; lumière au sol et brouillard éclairé rejoués à l'envers. |
| Étincelles et débris d'explosion | ✅ Fonctionne | Passés de la carte graphique au processeur pour être enregistrés. Autres nuages GPU (certaines flammes, pluie) : pas encore. |
| Réparation des véhicules (carrosserie, pièces, portières, moteur) | 🟡 Partiel | Carrosserie, pare-chocs et débris sans doublons validés ; moteur et essence remis après un gros crash. |
| Objets déplacés et cassés (panneaux, poteaux, poubelles, clôtures) | ✅ Fonctionne | Sondage par image, rotation avant choc, création immédiate des morceaux détachés (`0x50225D0`/`0x167C10`), lien fragment→parent moteur et squelettes ; banc, panneaux routiers, grillage, armoire et poteaux validés en jeu. |
| Trains à l'envers | 🧪 Codé, non vérifié | Pilotage direct des vitesses sur rail. |
| Reprise des PNJ et voitures, chargement des véhicules | ✅ Fonctionne | Vraie tâche rendue à chaque PNJ ; chargement rattaché à sa place exacte. |
| Police (étoiles, tenue, visage, voiture connus, zone) | ✅ Fonctionne | Restaure l'état exact des dossiers de police, y compris après « Alerte levée ». |
| Vêtements et coiffure du joueur | ✅ Fonctionne | Pièces portées et garde-robe restaurées. |
| Heure, Criminal Profile & Relationship | 🚧 En test | Annulation des écritures de stats et de `relationship.value`. |
| Sons du jeu à l'envers (audio rewind) | ✅ / 🚧 | Hook direct du copier-canal PCM du moteur audio (jusqu'à 12 canaux 48 kHz, anneau 16 s). |
| Rembobinage après la mort du joueur | ⏸️ Reporté | Exclu volontairement pour l'instant. |

---

## Architecture du code

```text
.
├── README.md                 # Vue d'ensemble du projet
├── CHANGELOG.md              # Historique complet des versions
├── CMakeLists.txt            # Configuration de compilation MSVC + tests hors jeu
├── b.sh                      # Script de build Release + suite de tests CTest
├── SDK/                      # En-têtes ViceHook, lib et simulateur hors jeu (vhsim)
├── src/
│   ├── plugin.cpp            # Boucle principale : enregistrement, rembobinage, relâchement, overlay
│   ├── timeline.h            # Historique 15 s, interpolation poses/positions, logique de réparation
│   ├── world.{h,cpp}         # Pools moteur (piétons, véhicules, objets/fragments, projectiles, balles, trains)
│   ├── poses.{h,cpp}         # Lecture et réinjection des squelettes (os + roues)
│   ├── particles.{h,cpp}     # Capture et rejeu inversé des nuages de fumée/feu (CPU)
│   ├── explosions.{h,cpp}    # Gel, annulation et reprise des explosions actives
│   ├── audio.{h,cpp}         # Enregistrement et rejeu audio PCM à l'envers
│   ├── stats.{h,cpp}         # Journalisation et annulation des stats (profil criminel, relation)
│   ├── tasks.{h,cpp}         # Copie et restitution des tâches IA des PNJ
│   ├── police.{h,cpp}        # Lecture et restauration des dossiers de recherche police
│   ├── clothes.{h,cpp}       # Lecture et restauration de la tenue et de la garde-robe
│   └── *_test.cpp / test.cpp # Tests unitaires hors jeu (7 suites CTest)
└── lab/
    └── lab.cpp               # Plugin RewindLab.asi (scènes de test automatisées via RewindLab.txt)
```

---

## Compiler, tester et installer

### Compiler et lancer les tests hors jeu
Depuis PowerShell ou Git Bash à la racine du dépôt :

```bash
cmake -B build -A x64
cmake --build build --config Release -- -m
ctest --test-dir build -C Release --output-on-failure
```

Ou directement sous Git Bash :

```bash
./b.sh
```

### Installer dans le jeu
Copier `build/Release/Rewind.asi` dans le dossier `mods/` de votre installation ViceHook.

---

## Licence et crédits tiers

- **Tenet-VI** est distribué sous licence **GNU GPL-3.0** (voir [LICENSE](./LICENSE)).
- **ViceHook SDK** (`SDK/`, [SDK/LICENSE-vicehook](./SDK/LICENSE-vicehook)) — licence **MIT** (Copyright © 2026 Ethan Aldrich).
- **GTA VI NativeDB** (`SDK/inc/natives.h`, [SDK/LICENSE-nativedb](./SDK/LICENSE-nativedb)) — issu de ScriptHook VI, licence **CC BY 4.0**.
- **Kerosene** (licence **MIT**) — disposition mémoire des dossiers de police (`src/police.cpp`, recherches de Gamen0ut) et méthode d'équipement des vêtements/garde-robe (`src/clothes.cpp`, recherches de nvianin et arcalone).
