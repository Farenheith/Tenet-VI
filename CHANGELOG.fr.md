[English](./CHANGELOG.md) | **Français**

# Journal des versions — Tenet-VI (GTA VI)

Ce fichier recense **toutes les versions** du mod, du plus récent en haut au plus ancien en bas. Il est conçu pour durer sur des centaines de versions sans devenir illisible.

## Conventions de suivi

- **Numérotation (`vMAJEURE.MINEURE.CORRECTIF`) :**
  - `MAJEURE` : jalon complet (ex. `v1.0.0` quand toutes les briques principales sont stables).
  - `MINEURE` : nouvelle fonctionnalité ou refonte d'un sous-système.
  - `CORRECTIF` : correction de bug, de crash, réglage fin ou optimisation.
- **Statuts obligatoires sur chaque version :**
  - `✅ Testé en jeu` : vérifié dans le vrai jeu (avec observations / mesures).
  - `🧪 Compilé hors jeu` : compile et passe les tests automatiques, pas encore vérifié en jeu.
  - `🚧 En cours` : chantier ouvert, pas encore figé.
- **Rubriques standard** (n'inclure que celles pertinentes) : *Ajouts*, *Corrections*, *Optimisations*, *Problèmes rencontrés & limites connues*, *Vérification / Mesures*.
- **Archivage longue durée :** lorsqu'une série mineure/majeure dépasse **30 entrées** (ou à chaque changement de version majeure), les anciennes entrées sont déplacées dans `docs/changelog/vX.Y.md` et liées dans la section **Archives** en bas de ce fichier.

---

## v0.8.7 — 2026-12-26
**Statut :** ✅ Testé en jeu (voitures refaites, conducteurs, phares, copies Sandevistan véhicule, explosions/roues et réactions PNJ vérifiés en jeu ; 8/8 tests hors jeu ; optimisation FPS encore ouverte)

### Corrections
- **Voitures refaites transparentes ou grises pendant le retour :** le jeu montre d'abord une doublure en fondu et cache la vraie voiture (module 30 de la visibilité) jusqu'à la fin du fondu, très lent pendant le ralenti. Le fondu est terminé d'un coup pendant un retour (`onStandInFade`, `0xA9A070`).
- **Voitures refaites sans phares la nuit** (vu en jeu : 29 sur 29 avec leurs feux, 0 sur 19 avant) : le jeu finit une voiture neuve une image après sa création ; changer ses pièces avant la laissait sans feux pour toujours. Le mod attend maintenant que les feux soient prêts (boucle d'attente sur `world::hasLights` dans `world::dress`). Les phares sont aussi notés, remis pendant le retour, puis rendus au jeu au relâchement.
- **Voitures refaites arrêtées ou vides sur la route après le retour :**
  - Remplacement du masque de conduite GTA V (`786603`) par la valeur native de GTA VI pour `TASK_VEHICLE_DRIVE_WANDER` (`0x104083`), évitant des filtres de recherche de nœuds routiers qui bloquaient les conducteurs refaits.
  - Quatre fils `makeDrivers` pour suivre les quatre `makeCars`, suppression du seuil `kEarly` qui sautait le conducteur d'une voiture déjà apparue, retrait des voitures sans conducteur au relâchement, placement au sol des voitures apparues tardivement avant dégel, frein à main coupé, moteur allumé, siège vérifié et `SET_VEHICLE_FORWARD_SPEED` posé avant de lancer la conduite.
- **Explosions de voiture retardées (~15 s après un retour sur explosif/bombe collante) et roues manquantes :**
  - `STOP_ENTITY_FIRE` était appelé avec `p1 = FALSE` (ce qui sautait le nettoyage feu véhicule `0xf96b70` et le drapeau `CFire` `0x80000`) et uniquement avant que le `SET_VEHICLE_FIXED` différé ne s'applique. Il est maintenant appelé avec `(TRUE, TRUE)` sur chaque réparation puis au relâchement, avec vérification de la santé moteur/réservoir/carrosserie et extinction locale.
  - Les projectiles tenus en main sont ignorés jusqu'au lancer (y compris une bombe collante lancée à bout portant qui colle à la voiture dès la première image) et détachés proprement avant suppression ou retour avant impact.
  - Désactivation de l'arrachement des roues sur les véhicules suivis (`SET_VEHICLE_WHEELS_CAN_BREAK`) pour qu'une explosion ne fasse plus perdre les roues après retour.
- **PNJ qui réagissent après le retour :** les nouveaux passants apparus pendant le retour sont eux aussi bloqués jusqu'au relâchement et leurs tâches de réaction sont nettoyées.
- **Voitures qui pilent ou mettent un coup de volant après avoir rembobiné un accident ou une queue de poisson :** les freinages d'urgence (`0x233`), arrêts post-choc (`0x23c`), coups de volant temporaires et missions de conduite vivent dans les arbres de tâches propres au véhicule (`CVehicleIntelligence`, `T0` à `+0x78` et `T3` à `+0x90`), séparés de la tâche `0x7b` du conducteur. Le mod enregistre et restaure désormais la mission de conduite `T0` (`0x12129F0`), purge les surcharges `T3` (`0x3797B0`), remet à zéro les commandes frein/frein à main/volant (`0x56B8E60`) et relance proprement la vitesse vers l'avant, sans dupliquer la tâche du conducteur dans le slot script 3.
- **Conducteurs encore en « road rage » après avoir rembobiné l'accident qui les a énervés :** le jeu garde la dispute avec le joueur à part des tâches du PNJ ; effacer ses tâches ne l'empêchait donc pas de continuer à se battre. Rewind note maintenant qui était en dispute et, au retour, met fin à celles qui n'avaient pas encore commencé. Vérifié en jeu : un homme qui se battait contre le joueur s'arrête et s'en va quand sa dispute est coupée ainsi ; 14 personnes énervées sur 10 rewinds, aucune encore en colère 8 s après (leur dispute s'était déjà éteinte pendant ces rewinds). Pas reproduit : un conducteur qui poursuit le joueur après un rewind.
- **Manette : LB + RB au lieu de L3 + R3**, qui sert aussi à la compétence spéciale. Il faut appuyer sur les deux ensemble : changer d'onglet dans la roue des armes ne rembobine donc pas. Tu retrouves l'arme en main, ou les mains vides, d'avant l'appui : le jeu en prend le premier instant pour un petit appui sur LB.
- **Une personne percutée juste après un rewind pouvait être dure comme du béton.** Si on relâche au milieu d'une chute, le mod en rejoue la fin en tenant le corps en place, et une voiture s'arrêtait net dessus. La voiture passe maintenant, et le corps est relâché avant qu'elle ne revienne dessus.
- **Copies Sandevistan du véhicule réduites aux roues** (vu en jeu avec un taxi, de jour et de nuit) : un taxi est une berline civile avec une autre carrosserie, que le jeu n'affiche pas sur une voiture créée civile. Le mod garde la carrosserie d'origine (première pièce de la liste) et change toutes les autres. Le défaut existait depuis la v0.7.8. Même fonction (`world::dress`) pour les voitures du trafic refaites.
- Quatre voitures refaites à la fois au lieu de deux. Retrait de `showWhole`, de la mesure os joueur par image (`poses::watch`) et des journaux de diagnostic provisoires des v0.8.4 à v0.8.6.

### Ajouts
- **Dépôt et configuration bilingues :** documentation par défaut en anglais (`README.md`, `CHANGELOG.md`) avec traductions françaises (`README.fr.md`, `CHANGELOG.fr.md`) ; `Rewind-effet.txt` accepte désormais les clés/valeurs anglaises et françaises et se réinitialise aux valeurs par défaut s'il est supprimé.

### Optimisations
- **FPS pendant le retour** (🧪 un seul essai comparé : environ 29 ms par image contre 33 avant, pire moment 30 contre 38) : véhicules et passants remis une image sur deux au-delà de 80 m, sur trois au-delà de 130 m ; passants immobiles une image sur huit ; tout est remis exactement au relâchement. Un trajet de nuit : environ 30 ms par image en conduite, 30 à 41 ms pendant le retour.
- **À-coup au démarrage du retour :** les dégâts de chaque véhicule étaient lus deux fois dans la même image. Une seule lecture maintenant, et pour ce qui est loin (plus de 80 m) et vu depuis moins d'une seconde, seulement la position, l'orientation et la mort.

### Vérification / Mesures
- Route, 15 s de retour complet : 100 voitures refaites sur 100, puis 15 sur 15 ; pleines et peintes sur les captures en jeu.
- Explosion près de passants annulée : 0 sur 39 réagit 2 s après.
- Démarrage : 117 ms avant, 8 à 42 ms après, au même endroit ; 46 ms en voiture.

### Problèmes rencontrés & limites connues
- Chaque natif retrouve l'entité derrière un compteur partagé par tous les fils du jeu (`0x4372D0`) : 1 µs, ou 6 dans une image chargée. Garder le verrou des natifs n'y change rien (essayé, retiré).
- Pendant le retour, une image peut encore prendre jusqu'à 43 ms de calcul au mod.
- 1 à 4 voitures refaites perdues par retour.

---

## v0.8.6 — 2026-12-26
**Statut :** 🚧 En cours (8/8 tests, mesure encore active, pas encore vérifié en jeu)

### Corrections
- **Voitures « semi-transparentes » :** les captures de la v0.8.5 montrent une voiture opaque (255) mais sans peinture, grise et mate jusqu'aux vitres : ses textures arrivent trop tard. Les voitures en attente sont maintenant sous le joueur (40 m) au lieu de loin de lui, et leur version détaillée est demandée 4 s avant qu'on les voie (`REQUEST_VEHICLE_HIGH_DETAIL_MODEL`, `SET_FORCE_HD_VEHICLE`).
- `showWhole` (v0.8.4) retiré : il ne servait à rien.

---

## v0.8.5 — 2026-12-26
**Statut :** 🚧 En cours (8/8 tests, build de mesure, pas encore vérifié en jeu)

### Corrections
- **Route vide après un long retour :** les voitures dépassées par le retour ne sont plus supprimées tant qu'aucune autre n'attend leur place, et restent au mod jusqu'à 700 m. Celles apparues après coup à plus de 200 m du joueur restent aussi.

### Problèmes rencontrés & limites connues
- La v0.8.4 n'a pas supprimé la semi-transparence (constaté en jeu). Le fondu de `+0x90` avance par image, pas avec l'horloge du jeu : ce n'était pas la cause. Mesure provisoire (captures et relevé d'état des véhicules via `fadePictures`), à retirer ensuite.

---

## v0.8.4 — 2026-12-26
**Statut :** 🧪 Compilé hors jeu (8/8 tests), pas encore vérifié en jeu

### Corrections
- **Voitures semi-transparentes en fin de long retour :** le jeu fait apparaître ce qu'il crée en fondu, à son horloge, dix fois plus lente pendant un retour. Les voitures recréées juste avant d'être vues étaient encore dans ce fondu, et devenaient pleines au relâchement (constaté en jeu en v0.8.3). `world::showWhole` les montre entières tout de suite, comme le jeu le fait lui-même.
- Une explosion annulée est oubliée pendant 0,4 s après le relâchement, et plus une seule fois.

### Vérification / Mesures
- v0.8.3 en jeu : 149 voitures recréées sur 180, 61 sur 61 encore là 2 s après, 273 intruses retirées, 758 identifiants sur 1850.
- PNJ paniqué après une explosion annulée (constaté une fois en jeu, v0.8.2 ou avant) : cause non prouvée. Le journal liste maintenant les PNJ qui réagissent 2 s après alors qu'ils étaient calmes (`2 s after, ped`).

---

## v0.8.3 — 2026-12-26
**Statut :** 🧪 Compilé hors jeu (8/8 tests), pas encore vérifié en jeu

### Corrections
- **Voitures traversées ou à moitié transparentes en fin de long retour (cause probable) :** le jeu ajoutait des voitures pendant le retour (292 mesurées), le mod les cachait et gardait un identifiant pour chacune ; à court d'identifiants, il ne voyait plus les suivantes. Elles sont maintenant supprimées, et le jeu est prié de ne plus en ajouter pendant un retour.
- Celles arrivées après le passage du joueur sont supprimées aussi.
- **Voiture qui s'envole (cause probable) :** deux voitures l'une dans l'autre au relâchement. Une voiture recréée n'apparaît plus avant son heure, et laisse sa place si une autre est au même endroit (moins de 2 m).

### Vérification / Mesures
- v0.8.2 en jeu : 143 voitures recréées sur 143, 14 conducteurs sur 14, et 79 sur 79 encore là 2 s après.
- Le journal donne le nombre de voitures retirées et les identifiants utilisés (`handles`).

---

## v0.8.2 — 2026-12-26
**Statut :** 🧪 Compilé hors jeu (8/8 tests), pas encore vérifié en jeu

### Corrections
- **PNJ qui réagissent à ce qui n'est plus arrivé** (coup de volant, écart) :
  - quand la limite de comportements gardés était atteinte (395 à 400 sur 400 en ville), leur réaction n'était pas effacée du tout. Elle l'est maintenant, et la limite passe à 600 ;
  - ils ne perçoivent plus rien pendant le retour ni 0,4 s après ;
  - un conducteur à moins de 80 m reprend sa conduite à neuf, car un coup de volant est caché dans sa tâche.
- **Voitures recréées qui disparaissent au relâchement :** elles restent au mod tant qu'elles sont à moins de 180 m, le jeu ne peut plus les retirer.

### Problèmes rencontrés & limites connues
- La v0.8.1 n'a pas supprimé les voitures à moitié transparentes en fin de long retour (constaté en jeu). Cause non prouvée. Nouvelles lignes du journal pour la trouver : `2 s after, of the cars close by` et `lost in the rewind`.

---

## v0.8.1 — 2026-12-26
**Statut :** 🧪 Compilé hors jeu (8/8 tests), pas encore vérifié en jeu

### Corrections
- **Voitures transparentes, conducteurs assis dans le vide :** cacher un véhicule le faisait disparaître en fondu, dix fois trop lentement pendant un retour. Il passe maintenant sous le sol d'un coup, avec ses occupants, et revient à sa place s'il doit rester.
- Les voitures recréées sont forcées opaques dès leur création (effet à confirmer en jeu).

### Optimisations
- Deux voitures recréées à la fois au lieu d'une. Mesuré avec la v0.8.0 : 45 sur 83 en 11 s, et 3 conducteurs.

---

## v0.8.0 — 2026-12-26
**Statut :** 🧪 Compilé hors jeu (8/8 tests), pas encore vérifié en jeu

### Ajouts
- **Les voitures supprimées par le jeu reviennent**, en plus du retour normal : celles passées à moins de 120 m du joueur sont recréées pendant le retour, même modèle et mêmes pièces (peinture, jantes…), et suivent leur trajet enregistré avec un conducteur.
- 70 au plus à la fois (le jeu en accorde 98 à un script) : celles que le retour a dépassées laissent leur place.
- Au relâchement, elles sont rendues au jeu et repartent à leur vitesse ; leur passé enregistré est gardé pour le retour suivant.

### Problèmes rencontrés & limites connues
- Le conducteur a le bon modèle, mais pas forcément les mêmes vêtements. Il reprend la route au hasard des intersections, pas sa destination exacte. Pas de passagers.
- Les dégâts d'une voiture supprimée ne sont pas remis.
- Près de la limite de véhicules du jeu, ceux ajoutés pendant le retour sont retirés au lieu d'être cachés.
- Journal : `Rewind: cars made again: X of Y`.

---

## v0.7.11 — 2026-12-26
**Statut :** 🧪 Compilé hors jeu (8/8 tests), pas encore vérifié en jeu

### Corrections
- **La voiture du joueur passait à travers des voitures immobiles :** celles que le jeu a posées sur la route après son passage sont cachées dès que le retour dépasse leur apparition (avant : à moins de 6 m seulement).
- Les véhicules jamais enregistrés (créés pendant le retour, ou venus de plus de 200 m) sont cachés aussi (`hideStrangers`).
- Au relâchement, ceux à moins de 100 m du joueur sont retirés, les autres redeviennent visibles.

### Problèmes rencontrés & limites connues
- Mesuré avec la v0.7.10, 15 s à fond : 349 des 689 véhicules enregistrés avaient été supprimés par le jeu. Ils ne reviennent pas, la route est donc plus vide.
- Les piétons apparus après coup ne sont pas cachés.

---

## v0.7.10 — 2026-12-26
**Statut :** 🧪 Compilé hors jeu (8/8 tests), pas encore vérifié en jeu

### Corrections
- **Voitures éloignées en roulant vite :** une voiture sortie des 200 m d'enregistrement revient maintenant en continu depuis l'endroit où elle est, au lieu de rouler librement puis de sauter à sa dernière position connue.
- Un déplacement de plus de 30 m entre deux lectures n'est plus pris pour une téléportation si un véhicule a pu le faire (90 m/s au plus).

### Problèmes rencontrés & limites connues
- Hors de portée, le trajet est une ligne droite : la voiture peut couper un virage au loin.
- Les voitures que le jeu a supprimées entre-temps ne reviennent pas. Leur nombre est noté dans `Rewind: start took`.

---

## v0.7.9 — 2026-12-26
**Statut :** ✅ Testé en jeu (Ocean Beach, foule et grenades, 4 retours sans problème), 8/8 tests

### Optimisations
- **Départ du retour sans attente :** les projectiles explosés (8 au plus) sont recréés pendant le retour, par un script à part (`makeGhosts`). Avant, le retour attendait plusieurs images par objet pendant que le monde continuait, puis tout sautait en arrière.

### Corrections
- Dans la foule, les passants et véhicules éloignés ne sautent plus à leur dernière position enregistrée : ils sont relus une fois au moment du départ (`lookOnceMore`).
- Foule : temps donné aux entités éloignées porté de 0,3 à 1 ms par image. Mesuré le 26/12 avec la version précédente : 342 à 448 passants et véhicules sur environ 900 sans lecture depuis plus d'une seconde (`missed` dans le journal), donc un saut assuré.
- Le temps passé à préparer le retour n'est plus retiré de l'enregistrement.

### Vérification / Mesures
- Nouvelle ligne du journal : `Rewind: start took ... ms`, avec la durée de chaque étape.
- Test du 26/12 : départ en 46 à 88 ms (dernière lecture 20 à 42, liste 25 à 40), 17 projectiles recréés sur 17, 106 à 229 entités non relues depuis 1 s (227 à 448 avant, autre lieu). Reste possible : alléger ces deux étapes.

---

## v0.7.8 — 2026-12-25
**Statut :** 🚧 En cours (copies et couleurs confirmées en jeu ; caméra libre compilée hors jeu, 8/8 tests)

### Ajouts
- **Sandevistan en véhicule :** jusqu'à 6 copies holographiques du véhicule conduit (même modèle, mêmes pièces, roues et portes comme à ce moment-là), avec le conducteur dedans. Le vrai véhicule et ses passagers gardent leurs couleurs.
- L'écart entre deux copies suit la longueur et la vitesse du véhicule ; elles durent 1,5 fois `duree`.

### Corrections
- Copies du véhicule sans couleur quand le retour remet le joueur dedans (saut en marche) : la caméra du rembobinage n'avait pas le même plan proche que celle du jeu (correction confirmée en jeu), ce qui faussait toutes les distances. Il est maintenant réglé, et lu à chaque image. L'effet suit aussi cette caméra sans retard (jusqu'à 1,84 m d'écart mesuré), et les copies partent en même temps que la couleur. Mesures dans le journal : `Rewind: effect, ...`.
- **Caméra libre jusqu'au bout :** quand le retour fait monter ou descendre d'un véhicule, la vue n'est plus rejouée ; elle garde l'angle du joueur et tourne au stick droit autour de lui, sans entrer dans les murs ni le sol. Au clavier et à la souris, l'angle reste fixe à partir de ce moment.

### Problèmes rencontrés & limites connues
- Les copies se préparent une par une après 2 s dans le véhicule : un rembobinage juste après être monté en montre moins.
- Pas de copie pour les trains. Les copies n'ont pas les dégâts du véhicule.
- À vérifier en jeu : vitres, fondu des copies, coût en images/s, à-coups pendant leur création, motos.

---

## v0.7.7 — 2026-12-25
**Statut :** ✅ Testé en jeu (Lucia à pied, de nuit, styles `edgerunners`, `rouge` et `rgb` ; 8/8 tests hors jeu)

### Ajouts
- **Onde d'entrée et de sortie :** la couleur part du joueur, balaie le sol, les murs puis le ciel, et revient vers lui au relâchement (environ 0,7 s).
- **Copies en hologramme :** corps translucide, contour lumineux et halo doux au lieu des aplats opaques.

### Corrections
- Décor lisible : étalonnage qui garde la luminosité et une partie des vraies couleurs, au lieu du vert presque noir.
- Les copies apparaissent et disparaissent en fondu (le début du fondu cache en partie les cheveux et vêtements qui se posent).
- L'arme tenue par le joueur garde ses couleurs.

### Optimisations
- Shaders préparés au chargement du mod et non plus au premier rembobinage.

### Problèmes rencontrés & limites connues
- Une copie presque effacée montre encore, un court instant, une fine trame de points.
- Coût : environ 46 à 50 images/s pendant un rembobinage avec l'effet, 50 à 51 sans.
- Pas testé avec cette version : en plein jour, en voiture, Jason, foule serrée autour du joueur (un passant collé à lui peut garder ses couleurs).

---

## v0.7.6 — 2026-12-25
**Statut :** ✅ Testé en jeu (Lucia à pied et assise en voiture, génération d'images DLSS arrêtée et x4 ; 8/8 tests hors jeu)

### Corrections
- **Sandevistan — détourage au pixel près (`effect.cpp`) :** le halo autour du joueur a disparu.
  - La silhouette vient du *stencil* du jeu (`0x41` corps et vêtements, `0x45` cheveux) ; la profondeur et les os ne servent plus qu'à savoir à qui est chaque pixel (joueur, copie ou passant).
  - Les copies sont cachées par ce qui passe devant elles.
  - L'effet est dessiné sur l'image finie du jeu, avant la génération d'images et avant l'interface : plus de décalage en x4, et la mini-carte garde ses couleurs.
  - En voiture, le joueur visible à travers les vitres garde ses couleurs.

### Optimisations
- La recherche du propriétaire se fait à la résolution interne du jeu (1280x720 ici), sur les pixels de personnages seulement. La profondeur est lue sur place, sans copie.
- Réglage `retard` supprimé (inutile ; ignoré s'il est encore dans le fichier).

### Problèmes rencontrés & limites connues
- Une copie qui vient d'apparaître peut avoir un instant le pantalon ou les cheveux étirés, ou des cheveux simplifiés.
- Une arme ou un objet tenu en main est teinté comme le décor.
- Si le filtre de couleur ou le débruiteur de VODKA est activé, l'effet pourrait ne pas s'afficher (non testé).
- Pas testé : Jason, une image affichée à une autre taille que la fenêtre, une autre carte graphique. Coût propre du shader non mesuré.

---

## v0.7.5 — 2026-12-25
**Statut :** 🚧 En cours (tissu/jean, brûlures molotov et prototype Sandevistan vérifiés en jeu ; autres points compilés hors jeu ; 8/8 tests hors jeu)

### Ajouts
- **Effet visuel Sandevistan — prototype (`effect.h`, `effect.cpp`, `effect_test.cpp`, `plugin.cpp`) — ✅ vu en jeu :**
  - Pendant le rembobinage à pied, des copies du joueur (même modèle et tenue) restent figées dans ses poses précédentes et s'effacent progressivement, colorées par un shader D3D12 (`presentRegister`) avec dégradé personnalisable (bleu → cyan → vert par défaut) et teinte du décor.
  - Fichier de réglages `Rewind-effet.txt` relu à chaque retour (sans recharger le mod) : `effet` (`sandevistan`, `basique`, `aucun`), `style` (`edgerunners`, `rouge`, `rgb`), couleurs hexadécimales libres (`fond`, `copie_debut`, `copie_milieu`, `copie_fin`), `force_fond`, `nombre_copies` (0 à 16), `ecart`, `duree`, `retard` (`-4` à `11`).
  - Isolé dans `src/effect.*` sans modifier la logique du rembobinage. Le masque du joueur est ignoré en véhicule (seul le fond reste teinté).
- **Caméra, vie et effets d'écran (`plugin.cpp`, `world.cpp`, `timeline.h`, tests ajoutés) — 🧪 compilé hors jeu :**
  - La vue est notée à chaque image : si le rembobinage fait monter ou descendre le joueur d'un véhicule, l'écran reprend la vue de ce moment-là (avant cela, la caméra reste libre).
  - Vie du joueur restaurée en continu pendant tout le rembobinage ; effets d'écran (`ANIMPOSTFX`) lancés après le moment affiché arrêtés au vol.

### Corrections
- **Pantalon / tissu simulé qui se déforme (`poses.cpp`, `poses.h`, `poses_test.cpp`) — ✅ vu en jeu (joueur, course et saut) :**
  - Pendant le rembobinage, le tissu simulé lisait la pose locale que le jeu venait de réécrire (joueur debout immobile) et tournait avec le temps ralenti (`0.1×`). Le mod prépare maintenant sa propre copie du squelette rembobiné (`posed()`) et fournit le temps réel au solveur tissu (`clothTime`).
  - Remappage os par os quand une ligne manque au lieu de laisser tout un morceau sur l'animation en direct.
- **Trace sombre et lueur du molotov (`world.cpp`, `particles.cpp`, `plugin.cpp`, `timeline.h`, tests ajoutés) — ✅ vu en jeu :**
  - Les brûlures au sol d'un molotov ou d'une explosion vivent dans un registre moteur dédié (`0xAB4E8A0`) que `REMOVE_DECALS_IN_RANGE` ne vide pas : `watchBurns`/`undoBurns` effacent celles créées après le moment montré en préservant les plus anciennes.
  - Les marques au sol classiques (sang, impacts) nées après le moment montré sont retirées par âge (`undoMarks`).
  - Suppression immédiate des effets de feu annulés (`Effect::undone`) pour éviter une lueur orange persistante 15 s après le retour.
- **Stabilité : deux gardes anti-crash (`world.cpp`, `timeline.h`, tests ajoutés) — 🧪 compilé hors jeu :**
  - Garde sur le calcul tissu (`+0x5068E66`) lorsqu'un point contient un NaN (`bad cloth points`).
  - Garde sur la spatialisation audio (`+0x1B65D`) lorsqu'un son a une direction nulle/invalide (`sounds from nowhere`).
- **Objets tenus en main & police (`world.cpp`, `plugin.cpp`, `timeline.h`, test ajouté) — 🧪 compilé hors jeu :**
  - Les objets lâchés par un passant reviennent sur le bon os de main et les réactions secondaires sont nettoyées.
  - Plafond police à 0 pendant 1 s après un retour à un instant sans étoile pour éviter les signalements tardifs.

### Problèmes rencontrés & limites connues
- **Sandevistan — détourage approximatif :** le découpage actuel repose sur 15 capsules autour des os (`kLimbs`), ce qui laisse encore un halo de décor non teinté autour du joueur (et fait passer la couleur des copies devant les murs/obstacles). Passage prévu vers un détourage au pixel près côté rendu D3D12.
- **Sandevistan en voiture / Jason :** pas de copies pour les véhicules ; non encore testé avec Jason.
- **Tissus :** vérifié sur Lucia en course et saut ; pas encore vérifié sur les passants ni en éjection de véhicule.

### Vérification / Mesures
- `8/8` tests hors jeu (`b.sh`, dont `effect_test`, `poses_test`, `particles_test`).
- Vérifié en jeu : course + saut en jean, molotov + retour, Sandevistan styles `edgerunners`, `rouge`, `rgb`, `basique` et `aucun` ; temps d'application `2,8–5,7 ms`, `0` écart squelette joueur.

---

## v0.7.4 — 2026-12-24
**Statut :** ✅ Testé en jeu (panneaux routiers cassés et circulation vérifiés en jeu ; 7/7 tests hors jeu)

### Corrections
- **Panneau routier qui se téléporte (`world.cpp`, `plugin.cpp`, `timeline.h`, test ajouté) :**
  - Quand un panneau se casse, le jeu laisse le morceau tombé en « physique seulement » pendant 3 secondes (ou jusqu'à ce qu'il s'éloigne) avant de l'inscrire dans sa file de création d'objets. Le mod se branche désormais sur la mise à jour des fragments (`0x50225D0`), marque immédiatement les morceaux détachés sans objet/ticket/refus et inscrit leur racine dans la file normale du jeu (`0x167C10`) pour qu'ils deviennent de vrais objets dès le choc, sans doublon.
  - Un objet n'est remis entier que lorsque sa première casse est annulée et que tous ses morceaux sont revenus. Vérifié en jeu : les panneaux routiers percutés reculent désormais fluidement dans l'air au lieu de se téléporter.
- **Voiture réparée trop tôt (`plugin.cpp`, `timeline.h`, test ajouté) :** une pièce qui se détache après le choc déclenchait la réparation complète. Les bosses partent maintenant au moment du choc qui les a faites.
- **Voitures et passants qui ne reculaient plus (`plugin.cpp`, `timeline.h`, test ajouté) :** les objets prenaient tout le temps d'enregistrement. Voitures et passants ont maintenant le leur, un objet immobile est regardé moins souvent, et le journal compte ceux qui ont été manqués.
- **Habits qui bavent (`poses.cpp`, test ajouté) :** le jeu calcule les vêtements à partir de l'image d'animation, pas du squelette affiché. La pose rembobinée y est maintenant écrite aussi, et dans les copies que le jeu en fait. L'emplacement de cette copie a été trouvé grâce aux notes de Kerosene.

---

## v0.7.3 — 2026-12-24
**Statut :** 🧪 Compilé hors jeu (7/7 tests hors jeu ; rien de cette version n'a encore été vu en jeu)

### Corrections
- **Voiture réparée qui ne redémarre pas (`world.cpp`, `plugin.cpp`) :** le jeu tient aussi une liste de raisons de ne pas rouler (moteur mort, plus d'essence…), et refuse de démarrer tant qu'il en reste une. Elles sont levées avant chaque essai, et le journal dit lesquelles.
- **Conducteur qui continue de se faire sortir tout seul (`plugin.cpp`, `timeline.h`) :** au relâchement, sa moitié de l'animation est arrêtée ; il est remis au volant s'il y était à ce moment-là.
- **Panneau tordu qui se redresse d'un coup (`plugin.cpp`, `timeline.h`) :** la forme enregistrée d'un objet figé est maintenant écrite directement, comme pour les voitures. Un objet qui tourne très vite passe aussi par les positions intermédiaires au lieu de sauter.
- **Habits qui s'étirent (`poses.cpp`, test ajouté) :** un morceau qui n'a pas d'équivalent dans l'enregistrement suit l'os le plus proche du corps au lieu de rester en arrière.

---

## v0.7.2 — 2026-12-24
**Statut :** ✅ Testé en jeu (grenade et explosions de types 2 et 3, huit explosions à la fois ; 7/7 tests hors jeu)

### Ajouts
- **Étincelles et débris d'explosion à l'envers (`particles.cpp`, test ajouté) :** la carte graphique les calculait seule, sans retour possible. Un octet de leur règle choisit entre carte graphique et processeur : ceux des explosions, les étincelles et les braises passent sur le processeur, où ils sont enregistrés comme la fumée. Aspect comparé en photo : identique.
- **Lumière et brouillard éclairé des explosions à l'envers (`particles.cpp`) :** ce sont des briques des particules, sautées pendant le rembobinage. Le mod les relance avec un temps de 0, comme le jeu le fait en pause.

### Problèmes rencontrés & limites connues
- Les autres nuages de la carte graphique (certaines flammes, pluie, insectes, éclats de choc) continuent d'avancer.
- Une grenade utilise environ 1 200 des 5 952 particules du processeur (contre 200). Huit explosions à la fois remplissent la réserve, mais c'était déjà le cas avant : 5 888 contre 5 863.

---

## v0.7.1 — 2026-12-24
**Statut :** 🧪 Publié (moteur et objets cassés testés en jeu ; 7/7 tests hors jeu)

### Corrections
- **✅ Testé en jeu — moteur calé après un gros choc annulé (`world.cpp`, `plugin.cpp`, `timeline.h`) :**
  - Cause : un réservoir percé se vide, et la réparation du jeu ne remet pas l'essence ; un moteur trop abîmé est aussi marqué « hors service ». Dans les deux cas, le jeu refuse de démarrer sans rien dire.
  - La marque est enlevée et l'essence d'avant remise juste avant de démarrer. Pendant 1,5 s après le relâchement, un moteur qui cale est relancé.
  - Vérifié : réservoir détruit (l'ancienne version laissait la voiture en panne), puis plusieurs vrais accidents, voiture retournée comprise : moteur allumé, santé 1.00, aucun moteur encore calé.
- **✅ Testé en jeu — plantage du mod au relâchement (`explosions.cpp`, test ajouté) :** une explosion déjà libérée par le jeu pendant le rembobinage était encore modifiée. Le test échoue sur l'ancien code et passe sur le nouveau ; plus aucune faute sur les rembobinages suivants.
- **✅ Testé en jeu — objets cassés ou pliés qui ne revenaient pas (`world.cpp`, `plugin.cpp`, `timeline.h`) :**
  - Objet remplacé par ses morceaux (banc) : le jeu le cache pour une raison que `SET_ENTITY_VISIBLE` n'enlève pas. Toutes les raisons présentes sont levées.
  - Panneau ou grillage : à la casse, la liste des morceaux raccourcit sans que rien ne soit marqué cassé. Une liste plus courte compte maintenant comme une casse.
  - Objet plié (armoire électrique, petits poteaux) : rien ne manque, seuls les os ont tourné. Ils sont comparés à leur pose d'origine.
  - Objet apparu dans la mémoire du mod juste avant le choc : il est considéré comme déjà là avant, sinon il n'était pas réparé.
  - Vérifié sur photos avant / choc / après : banc, panneau STOP, deux pans de grillage, armoire et poteaux. Pas de preuve nette pour la cabine téléphonique.
- **🧪 Compilé hors jeu (7/7 tests), PAS encore essayé en jeu — objets, fragments et panneaux qui ne revenaient pas / s'enfonçaient dans le sol (`world.h`, `world.cpp`, `timeline.h`, `plugin.cpp`, `test.cpp`) :**
  - **Rotation d'avant choc enregistrée (`world::movedObjects`, `eulerFromMatrix`) :** avant, seule la position d'avant choc était sauvegardée et la rotation était copiée *après* le choc, ce qui replaçait poteaux, panneaux et poubelles penchés ou couchés dans le sol. La détection se déclenche désormais aussi sur une simple inclinaison (`>= ~1,1°`) même si le pied de l'objet n'a pas bougé de 2 cm.
  - **Sondage des objets à chaque image (au lieu de 10 Hz) + passe dédiée avant les PNJ/véhicules + rayon 80 m :** les objets du décor convertis au choc ou cassés sur la première image ne sont plus manqués entre deux sondages ni privés d'échantillons par la limite de 1 ms quand il y a du monde.
  - **Fragments cassés reliés directement au parent par le moteur (`CObject+0x101 & 0x40`, `CObjectECS_C0A+0x27C`, `0x4DE7C70`) :** plus besoin de deviner les débris au hasard ; chaque morceau arraché (panneau, clôture, pare-chocs, roue…) connaît son parent exact. Même si la base d'un panneau ne bouge pas, elle est immédiatement suivie comme intacte avant la casse, et même une entité statique (`CBuilding`) cassée est réparée via `0x2BF83F0`.
  - **Comptage réel des morceaux cassés (`fragCacheEntry+0x180`) + remise à zéro du squelette (`0x51E6CF0` -> `0x12F6B30`) + poses des objets fragmentés :** une casse partielle (« un bout de panneau ») est détectée dès le premier groupe manquant, la réparation remet les morceaux et les os au repos, et les panneaux/barrières pliés se redressent à l'envers.
- **🧪 Compilé hors jeu, PAS encore essayé en jeu — tout ce qui a changé est noté, et remis (`plugin.cpp`, `world.cpp`, `timeline.h`) :**
  - Objets : un objet qui était immobile au moment où l'on revient reste endormi au relâchement (avant, le mod le réveillait et il tombait). Un objet cassé est réparé (`FIX_OBJECT_FRAGMENT`) et ses morceaux disparaissent, comme pour les voitures.
  - Objets, 2e rembobinage de suite : la position d'avant le premier rembobinage servait de point de départ ; elle est oubliée.
  - Portières : remises à chaque image pendant le rembobinage, plus seulement à la fin, et déverrouillées d'abord.
  - Moteur, sirène, alarme, verrouillage : une seule table (`kSwitch`), une ligne par interrupteur.
  - Vitesse de rotation rendue aux voitures et aux objets relâchés en plein mouvement.
  - `SET_VEHICLE_UNDRIVEABLE` plantait sur les véhicules sans ce composant (3 fois le 24/12, puis désactivé par ViceHook) : vérifié avant l'appel.
  - Banc d'essai : `mark` / `compare` comparent aussi tous les objets, moteurs, portières, verrous et sirènes.
- **PNJ et voitures qui reprennent leur action (`tasks.cpp`, `plugin.cpp`) :** le mod garde une copie de la vraie tâche de chaque PNJ (conduire, poursuivre, marcher…) et la lui rend au relâchement s'il en a changé. Un passager déjà en train de descendre d'une voiture qui roule reprend aussi son action d'avant.
- **Étoiles (`plugin.cpp`) :** le niveau de recherche recule pendant le rembobinage et il est maintenu 1,5 s après le relâchement.
- **La police revient à ce qu'elle savait (`police.cpp`) :** ses dossiers (tenue, visage, voiture, zone, niveau des étoiles rouges, temps restant) sont notés 4 fois par seconde et remis au rembobinage. Une alerte levée entre-temps est recréée. Disposition des dossiers reprise de Kerosene (MIT).
- **Les vêtements reviennent (`clothes.cpp`) :** les pièces portées (coiffure et sac compris) et la garde-robe sont notées à chaque changement et remises. Méthode reprise de Kerosene (MIT).
- **Mode concentration (`plugin.cpp`) :** en voiture, L3 + R3 pressés pile ensemble l'allumaient parfois ; il est coupé aussitôt.
- **Voitures l'une sur l'autre (`plugin.cpp`) :** une voiture arrivée plus tard que le moment où l'on revient est effacée, avec ses occupants et son chargement, si une autre occupait sa place.
- **Peur annulée (`plugin.cpp`) :** les signalements d'une explosion annulée sont effacés, les gens ne la fuient plus.
- **Voitures (`plugin.cpp`) :** une voiture qui n'a pas repris sa vitesse au relâchement est poussée pendant 0,15 s.
- **Portières (`plugin.cpp`, `timeline.h`) :** l'ouverture des 6 portes est enregistrée, et remise au relâchement.
- **Chargement des véhicules (`world.cpp`, `plugin.cpp`, `timeline.h`) :** un objet qui se décroche est raccroché à sa place exacte.
- **Crépitements (`audio.cpp`) :** le jeu copie aussi, avec la même fonction, des sons qui entrent dans son mixage ; le mod les mêlait à la sortie et rejouait les deux par morceaux. Il ne touche plus qu'à la sortie finale.

### Mesuré en jeu
- Flics descendus de leur voiture : remis dedans, ils y restent et repartent (0 → 12,9 m/s après environ 2 s).
- Après une explosion : 23 personnes et voitures sur 24 repartent tout de suite, la dernière après environ 3 s.
- Trois rembobinages de suite : 0 conducteur sur 24 descend de sa voiture.
- Police, 8 cas, dossiers comparés octet par octet avant / après et étoiles vérifiées à l'écran : rien → 3 étoiles ; 2 → 5 ; rouges → 3 ; voiture reconnue puis oubliée ; changement de voiture et de tenue ; alerte levée ; semée ; alerte terminée à 2 étoiles.
- Poursuite avec de vrais policiers : elle continue pendant 12 s après le relâchement.
- Tenue : 11 pièces changées, 0 différence après le rembobinage, vérifié à l'écran.
- Trafic : aucun nouvel empilement sur 6 rembobinages, 11 voitures effacées.
- Pêche géante : explosée avec son pick-up, revenue attachée dessus, pick-up réparé, encore en place plus d'une minute après.

### Problèmes rencontrés & limites connues
- Une fois sur 4, le cas « voiture et tenue » a fini à 3 étoiles au lieu de 2, mesuré 3 s après le relâchement ; sans doute les policiers sur place. Au relâchement même, identique 3 fois sur 3.
- Une baisse naturelle du niveau d'alerte (3 → 2 avec le temps) n'a pas été essayée.
- Les vêtements ont été changés par le banc d'essai, pas dans un vrai placard ou magasin.
- Une voiture pas encore arrivée dont la place est libre reste là, à son point d'arrivée.
- Une fois, un chauffeur de semi est descendu après le relâchement ; non reproduit ensuite.
- Portières : le journal en compte 1 ou 2 remises sur le trafic, mais l'image n'a pas été vérifiée.
- **Crépitements pendant le rembobinage :** correction ci-dessus ; le cas qui les causait (une 2e source sonore active) ne s'est pas encore représenté depuis. Un son témoin joué par une autre application ressortait intact du mélangeur Windows ; reste à vérifier avec d'autres périphériques de sortie audio ou un navigateur actif en parallèle.
- Les PNJ d'une mission ne reçoivent pas de tâche ; les animaux non plus (cela les fige).

---

## v0.7.0 — 2026-12-24
**Statut :** 🚧 En cours (roues, explosions et retour de la grenade : ✅ testés en jeu ; pare-chocs des PNJ, son inversé, profil criminel, parachutes, vélos/motos : pas encore vérifiés en jeu)

### Ajouts & Corrections
- **Animations inversées complètes même lors d'un changement d'arme/accessoire en main (`timeline.h`, `poses.cpp`, `poses_test.cpp`) :**
  - Remappage désormais fait **part par part** (`PartRef` : pointeur de part + plage d'os) : lorsqu'une grenade, une arme ou un accessoire s'attache ou se détache (ce qui modifiait `partsHash` et faisait rejeter toute la pose de Lucia en `other`), chaque part intacte (notamment `Part 0` corps/bras/tête et `Part 3` cheveux) continue d'être rejouée à 100 % à l'envers sans aucun étirement de texture.
- **Roues des véhicules (braquage gauche/droite + rotation des roues en arrière + suspension) (`poses.h`, `poses.cpp`, `world.h`, `world.cpp`, `timeline.h`, `plugin.cpp`) :**
  - **Cause racine :** la fonction du jeu utilisée pour retrouver une entité (`0x526E340`) ne connaît que les piétons. Aucune voiture n'avait donc ses roues ni ses os enregistrés. Remplacée par `0x4372D0` (toutes les entités), aussi pour les trains.
  - Le jeu réécrit les os des roues après les autres (`0x4E2A0D0`) : la pose est remise juste après (`onWheels`). Le vrai braquage est dans les os ; les champs `steer`/`susp` lus avant valaient toujours 0, supprimés.
  - La voiture du joueur est enregistrée à chaque image (à 20 fois par seconde, les roues tournent trop vite). Un os illisible ne fait plus rejeter toute la pose.
- **Réparation complète des voitures de PNJ (pare-chocs / pièces détachées) (`timeline.h`, `world.cpp`, `plugin.cpp`) :**
  - Suivi de `GET_VEHICLE_NUM_OF_BROKEN_OFF_PARTS` et `GET_VEHICLE_NUM_OF_BROKEN_LOOSEN_PARTS` à chaque échantillon (intervalle dégâts abaissé à `0,25 s`, allocation de handles doublée à `24/appel`) : un pare-choc ou capot arraché déclenche immédiatement `SET_VEHICLE_FIXED` même si `body` reste à `1.00`.
- **Fin des pièces de voiture en double après une explosion (`plugin.cpp`, `world.cpp`, `timeline.h`) :**
  - **Cause :** un morceau arraché était traité comme un objet qui existait déjà avant l'explosion. Il restait donc à côté de la voiture réparée (jusqu'à 28 morceaux et roues pour deux voitures).
  - Un objet né à moins de 10 m d'une voiture, au moment où elle perd une pièce ou explose, est maintenant un morceau de cette voiture. Il revient vers elle, disparaît quand elle se répare, et est supprimé au relâchement. Les débris du décor sont épargnés.
  - `DELETE_ENTITY` ne supprimait rien : le jeu ne laisse un script supprimer que ce qui lui appartient (`SET_ENTITY_AS_MISSION_ENTITY` d'abord). Même correction pour les projectiles.
- **Les voitures réparées ne rebrûlent plus (`plugin.cpp`) :** le feu laissé par une explosion annulée est éteint (15 m autour) ; avant, il pouvait refaire mourir la voiture quelques secondes plus tard.
- **Pièces desserrées :** `GET_VEHICLE_NUM_OF_BROKEN_LOOSEN_PARTS` vaut 1 sur une voiture intacte et baisse ensuite ; il était lu à l'envers.
- **Explosions toujours visibles & fin du trait orange sur les grenades (`particles.cpp`, `plugin.cpp`) :**
  - **Cause racine :** rembobiner relançait des effets que le jeu avait déjà arrêtés (pots d'échappement, pneus) et plus rien ne les arrêtait ensuite. Ils s'accumulaient jusqu'à 512/512, et plus aucune explosion ne pouvait naître. Ils sont maintenant arrêtés à nouveau au bon moment.
  - L'occupation est lue dans la vraie table du jeu, avec **64 emplacements** gardés libres.
  - Suppression du trait 2D orange (`drawLine`) par-dessus la grenade/Molotov/roquette 3D quand son modèle 3D est présent.
- **Son du jeu entièrement en marche arrière (`audio.h`, `audio.cpp`, `audio_test.cpp`) :**
  - Hook direct du copier-canal PCM du moteur audio du jeu (`0x5267620`, appelé juste avant `ISpatialAudioObjectRenderStream::EndUpdatingAudioObjects` sur jusqu'à 12 canaux float32 48 kHz) — fonctionne sur tous les setups (stéréo, 5.1, 7.1/8ch, Spatial Audio et fallback VODKA, sans dépendance COM/WASAPI), avec anneau de 16 s par canal et fondus 5 ms anti-clic.
- **Criminal Profile (Professionnel / Endurci / Violent / Psychopathe / Irrécupérable), Relationship & Police Heat (`stats.h`, `stats.cpp`, `stats_test.cpp`) :**
  - Journal des écritures de stats (`SetInt` `0x330CC10`, `IncInt` `0x330C9C0`, `SetFloat` `0x330CD20`, `IncFloat` `0x330CAE0`) annulé en ordre inverse au relâchement, complété par le snapshot/rollback de `relationship.value`, `police.heat_tier` et des tables de scores de comportement dans `0xA94B7A8 -> +0x140`.
- **Parachutes, vélos & motos (`timeline.h`, `plugin.cpp`) :**
  - Suivi de `GET_PED_PARACHUTE_STATE` et `IS_PED_IN_PARACHUTE_FREE_FALL` limité au joueur (évite le fault sur les PNJ/animaux sans composant parachute) : empêche les chutes factices (`keepFalls`) en l'air, rouvre la voile si on revient en phase ouverte ou annule une ouverture prématurée si on revient en chute libre ; guidons et roues de vélos/motos suivis nativement.

### Vérification / Mesures
- Compilation MSVC Release (`/W4 /WX`) : **0 erreur, 0 avertissement**.
- Tests hors jeu (`ctest`) : **7/7 réussis** (`timeline`, `rewind_world`, `particles`, `poses`, `explosions`, `audio`, `stats`).
- En jeu, roues : `wheels 0` -> `wheels 423` ; les os des roues avant tournent et braquent à gauche puis à droite pendant le rembobinage.
- En jeu, grenade : explosion visible, puis fumée -> feu -> plus rien à l'envers ; le bras reprend la grenade, munitions `3 -> 4`.
- En jeu, deux voitures explosées : 28 morceaux et roues -> 0 après rembobinage, voitures toujours intactes 21 s plus tard. Voiture de la circulation : 6 -> 0. Relâché avant l'explosion : épaves et morceaux restent.
- En jeu, effets : 66 à 96 sur 512 après 8 rembobinages d'affilée (avant : 512/512).

### Problèmes rencontrés & limites connues
- Grenade encore en l'air : sa suppression a la même correction que les morceaux de voiture, mais n'a pas été revérifiée en jeu (pas de manette branchée).
- Les étincelles calculées par la carte graphique ne reculent pas : si on rembobine juste au moment de l'explosion, elles finissent leur course vers l'avant.

---

## v0.6.1 — 2026-12-24
**Statut :** ✅ Testé en jeu (`2/2` et `3/3 ghosts` propres, 0 plantage ; pistes animations/roues/pare-chocs reprises dans `v0.7.0`)

### Corrections
- **Fin du bandeau géant « étiré » sur les projectiles / balles (`plugin.cpp`) :** `drawLine()` de ViceHook attend une largeur en **fraction de la hauteur de fenêtre** (`0.002f` ≈ 2 px en 1080p) et non en pixels ; passer `2.5f` / `4.0f` dessinait un bandeau de 250 % à 400 % de la hauteur de l'écran en diagonale par-dessus la grenade 3D. Passé à `0.0020f` (traînée de projectile) et `0.0040f` / `0.0018f` (balles), avec filtrage écran resserré (`[-0.05..1.05]`), filtrage de distance (`0,03..25 m`) et fenêtre d'affichage minimale (`0,15 s`) pour les trajectoires très courtes.
- **Capture de 100 % des balles tirées (`world.h`, `world.cpp`, `plugin.cpp`) :** ajout du hook `CBullet::~CBullet` (`0x1206FC0`) qui enregistre les segments de chaque balle juste avant sa destruction (les tirs courts/à impact immédiat naissaient et disparaissaient dans la même frame avant le tick script, d'où `0 bullets` en `v0.6.0`).
- **Cheveux de Lucia et os secondaires/scales (`timeline.h`, `poses.cpp`, `poses_test.cpp`) :**
  - Sauvegarde et restauration du **scale** de chaque os (Lucia a 339 os avec `scale != 1.0`, dont les 43 os du Part 3 de la tête/cheveux à `scale = 1.05`) ainsi que des **transforms locaux** (`*skeleton + 0`) en plus des transforms object-space (`rows`).
  - Ajout du hook post-passe (`0x4EECDC0`) appelé immédiatement après `0x4DA5740` : ré-applique la pose tenue si les contrôleurs secondaires/cheveux/expressions modifient le squelette juste après la passe principale.
  - Validation anti-corruption (`validRow`) à la lecture des os (`NaN`/infini, quaternion hors norme, décalage aberrant).
- **Oiseaux en vol qui ne tombent plus au sol (`timeline.h`, `plugin.cpp`) :** détection via `_GET_IS_BIRD` + hauteur au-dessus du sol (`> 0,7 m`). Les oiseaux en vol ne passent plus dans la logique de chute/ragdoll, gardent leurs tâches pendant le rembobinage, et reçoivent au relâchement une impulsion de portance + `TASK_FLY_TO_COORD` dans leur direction de vol.

### Vérification / Mesures
- Compilation MSVC Release (`/W4 /WX`) : **0 erreur, 0 avertissement**.
- Tests hors jeu (`ctest`) : **5/5 réussis** (dont `poses_test` vérifiant `scale`, `locals` et ré-application après `kPostPass`).

---

## v0.6.0 — 2026-12-24
**Statut :** ✅ Testé en jeu (3 bugs visuels/comportementaux identifiés et corrigés en `v0.6.1`)

### Ajouts
- **Balles de pistolet / fusil qui rentrent dans le canon (`world.cpp`, `plugin.cpp`) :**
  - Lecture directe de la liste des balles actives du moteur (`CBulletManager` à `0x95874F8` / `0x95871D8`), enregistrant chaque trajet exact `canon -> impact` (joueur et PNJ dans un rayon de 120 m).
  - Pendant le rembobinage : l'impact de balle s'efface au mur/véhicule au moment exact où la balle en ressort, puis un trait lumineux doré/blanc-chaud remonte en 3D depuis l'impact jusque dans le canon de l'arme (suivi du `+1` dans le chargeur).
- **Retour visuel en 3D des grenades, Molotovs, bombes collantes et roquettes après explosion (`timeline.h`, `plugin.cpp`) :**
  - Enregistrement de la clé de modèle 64 bits (`GET_ENTITY_MODEL`) de chaque projectile lancé.
  - Même si le projectile a déjà explosé et été détruit par le jeu, le mod fait réapparaître un objet 3D sans collision identique au début du rembobinage : dès que le curseur repasse l'explosion, la grenade / bouteille Molotov / roquette sort de la boule de feu qui se referme, repart en tournant sur sa trajectoire exacte avec une légère traînée, et rentre dans la main / le lanceur au moment du `+1` (puis est proprement supprimée au relâchement).

### Problèmes rencontrés & limites connues
- **Constaté en jeu (24/12 01:34) :**
  - `drawLine` appelé avec `2.5f`/`4.0f` au lieu de fractions d'écran (`0.002f`/`0.004f`), créant un bandeau géant traversant l'écran sur les projectiles qui reviennent.
  - `0 bullets (0 drawn)` dans `ViceHook.log` car les balles à impact rapide étaient détruites avant le tick script.
  - Cheveux de Lucia parfois détachés/étirés du crâne (transforms locaux + scales + passe post-squelette `0x4EECDC0` non restaurés).
  - Oiseaux en vol tombant au sol au relâchement (perte de tâche de vol après dégel).
  - Tous corrigés en **`v0.6.1`**.
- Les douilles éjectées ne sont pas encore suivies séparément.

### Vérification / Mesures
- Compilation MSVC Release (`/W4 /WX`) : **0 erreur, 0 avertissement** ; **5/5 tests hors jeu réussis**.
- **Mesures réelles en jeu (`ViceHook.log`, session du 24/12 01:34) :** 0 plantage, `3–4 ghosts` créés par rembobinage, `1 proj undone`, `0 bullets (0 drawn)`, `987–995` particules replacées (`16 kept alive`), `apply 3,07–5,52 ms`.

---

## v0.5.2 — 2026-12-24
**Statut :** ✅ Testé en jeu (pool d'effets débloqué et projectiles annulés confirmés)

### Corrections
- **Correction des explosions sans visuel (saturation 512/512 du pool d'effets, `particles.cpp`) :** en `v0.5.1`, garder 120 à 160 effets d'ambiance vides/GPU (0 particule CPU) remplissait les 512 emplacements du pool d'effets du jeu (`512 effects`), empêchant les nouvelles explosions de créer leur boule de feu. Désormais :
  - les effets n'ayant produit **aucune particule CPU** ne sont plus jamais retenus ;
  - les anciens effets non retenus sont nettoyés de `g_effects` pour connaître la pression réelle ;
  - le plafond retenu (`dynamicHeldCap`, max 96) s'adapte dynamiquement pour toujours laisser **au moins 96 emplacements libres** dans le pool de 512 pour les nouvelles explosions et flammes.
- **Moins de micro-réparations parasites (`timeline.h`) :** seuil de réparation partielle relevé de `0,1 %` à `1 %` (`0.01f`) pour éviter les réparations répétées sur de minuscules dérives moteur/réservoir (`body 1.00 -> 1.00, old dents kept`).
- **Munitions finies sur la commande `give` (`lab/lab.cpp`) :** désactive les munitions infinies et met **20 munitions** sur les 5 armes explosives pour pouvoir vérifier le retour `+1` au rembobinage.

### Problèmes rencontrés & limites connues
- Les projectiles déjà explosés et les balles de pistolet/fusil n'avaient pas encore de retour visuel jusque dans la main / le canon (ajouté en `v0.6.0`).

### Vérification / Mesures
- Compilation MSVC Release (`/W4 /WX`) : **0 erreur, 0 avertissement** ; **5/5 tests hors jeu réussis**.
- **Mesures réelles en jeu (`ViceHook.log`, session du 24/12 01:21) :** effets retenus descendus de `160` à `16 kept alive`, `1 266 – 1 343` particules replacées par image, `1 proj undone` confirmé sur chaque lancer, `apply 2,76 – 3,04 ms`, `0` plantage.

---

## v0.5.1 — 2026-12-24
**Statut :** ✅ Testé en jeu (projectiles annulés confirmés, mais pool d'effets saturé à 512/512 bloquant le visuel des explosions — corrigé en `v0.5.2`)

### Ajouts
- **Rembobinage des munitions, chargeurs et armes en main (`plugin.cpp`) :** enregistrement continu de l'arme tenue, du nombre total de munitions par type (pistolets, fusils, grenades, Molotovs, bombes collantes, roquettes…) et du chargeur en cours. Pendant le rembobinage, le compteur de munitions et le chargeur remontent en temps réel, et si la dernière grenade/arme avait été lâchée ou changée, elle revient en main.
- **Suivi temps réel des projectiles en vol (`world.cpp`, `plugin.cpp`) :** lecture directe du pool de projectiles du jeu (`0x99AAF70`) à chaque image. Une grenade, un Molotov ou une roquette encore en l'air repart à l'envers vers la main ; si le rembobinage remonte avant le lancer, le projectile est caché puis supprimé au relâchement pour ne pas exploser une seconde fois.

### Corrections
- **Fin des textures étirées / « qui bavent » sur les PNJ frappés (`poses.cpp`, `timeline.h`, `plugin.cpp`) :** le remappage d'os entre niveaux de détail de la `v0.5.0` pouvait écraser seulement une partie du squelette (ou remapper après perte d'un chapeau/accessoire qui décale les indices), laissant certains os bloqués dans la pose en direct. Le remappage exige désormais des parties de modèle strictement identiques (`partsHash`) **et** 100 % des os courants couverts (`matched == count`). Les PNJ ne sautent plus non plus la mise à jour de position/rotation.
- **Relâchement propre en pleine chute ou bagarre (`plugin.cpp`) :** la poursuite forcée d'une chute (`keepFalls`) ne se déclenche plus que si le PNJ est vraiment au sol ou mort (`drop >= 0,35 m`), au lieu de forcer un PNJ encore presque debout à tomber puis se relever entièrement. Suppression du conflit entre `g_easing` et `g_falls`, délai de relevé réduit à `0,5 s`, et libération immédiate si le joueur refrappe le PNJ pendant la transition.

### Problèmes rencontrés & limites connues
- **Saturation 512/512 du pool d'effets en jeu** (`512 effects, 120–160 kept alive, 0 evicted`) : les effets d'ambiance vides retenus bouchaient le pool et empêchaient les nouvelles explosions d'afficher leur boule de feu (corrigé en `v0.5.2`).
- Micro-réparations répétées `body 1.00 -> 1.00, old dents kept` sur petites variations moteur/réservoir (corrigé en `v0.5.2`).
- Si une grenade ou un Molotov a **déjà explosé** (objet supprimé par le jeu), l'explosion et le feu reviennent à l'envers et le `+1` revient bien dans la main/munitions, mais l'objet physique de la grenade déjà détruite ne réapparaît pas encore en vol entre l'explosion et la main.
- Les balles de pistolet/fusil sont instantanées dans le moteur : le chargeur et les munitions remontent bien, mais il n'y a pas encore de traînée de balle visuelle à l'envers.

### Vérification / Mesures
- Compilation MSVC Release (`/W4 /WX`) : **0 erreur, 0 avertissement** ; **5/5 tests hors jeu réussis**.
- **Mesures réelles en jeu (`ViceHook.log`, session du 24/12 01:13–01:16) :** `1 proj undone` confirmé sur 3 lancers consécutifs, `apply 2,85 – 3,59 ms`, `0` plantage ; saturation `512 effects` identifiée et corrigée en `v0.5.2`.

---

## v0.5.0 — 2026-12-24
**Statut :** ✅ Testé en jeu (aucun plantage ; 2 bugs de comportement repérés et traités en `v0.5.1`)

### Corrections
- **Plafond de 400 handles supprimé (`world.cpp`) :** lecture directe du vrai pool de handles du jeu (`0x98F84A0`, vérifié via `0xD3BB32`). Le mod alloue désormais dynamiquement tant qu'il reste au moins 25 % (minimum 128 emplacements) libres dans le pool, et donne la priorité aux véhicules les plus proches du joueur au lieu de parcourir le pool dans l'ordre brut.
- **Réparation des véhicules calibrée pour GTA VI (`timeline.h`, `plugin.cpp`) :** les natives `GET/SET_VEHICLE_BODY_HEALTH`, `ENGINE_HEALTH` et `PETROL_TANK_HEALTH` fonctionnent sur une échelle `0.0 .. 1.0` dans GTA VI (et non `0 .. 1000` comme dans GTA V). Les seuils de détection petit choc / gros choc sont recalibrés (avec compatibilité automatique `0..1000` pour le simulateur), le journal affiche `%.2f -> %.2f`, et l'état de dégâts suivi est mis à jour immédiatement après réparation pour éviter les appels en boucle pendant que `SET_VEHICLE_FIXED` se propage.
- **Réserve d'effets fumée/feu priorisée (`particles.cpp`) :** suivi du pic de particules CPU par nuage/effet, plafond souple ramené à 160 effets (sur 512) avec éviction propre des effets d'ambiance vides ou plus anciens au profit des gros effets récents (explosions, Molotovs). Ajout de gardes sur pointeurs nuls (`effect[+0]` et `cloud[+0x90]`).
- **Remappage des animations entre niveaux de détail (`poses.cpp`, `timeline.h`) :** lorsque le niveau de détail (LOD) d'un personnage ou véhicule change, le mod réinjecte désormais chaque os commun en passant par la table `boneId -> row` du modèle (mise en cache par layout, zéro allocation par image) au lieu d'abandonner toute la pose.
- **Protection contre le crash moteur `0x1FD4CFE` (`explosions.cpp`) :** cause identifiée dans le binaire du jeu (`0x1FD4C30`) — lorsque le jeu teste une entité non-piéton (ex. véhicule) qui possède un piéton attaché avec un sous-objet `0x4F01450` actif, l'instruction à `+0x1FD4CFE` déréférence `rbx` nul (`[rbx + 0x5A1]`). Un garde sur `0x1FD4C30` intercepte uniquement ce cas précis (sans fuite de verrou) et compte les plantages évités (`fireGuard`).

### Optimisations
- **Enregistrement priorisé par distance (`plugin.cpp`) :** tri des entités proches en premier ; passe prioritaire à **20 Hz** (`0,05 s`) pour tout ce qui est à ≤ 45 m et les objets déplacés, puis partage du budget restant (`1 ms`) à **~8 Hz** (45–100 m) et **~3 Hz** (100–200 m). Lecture des squelettes (`poses::read`) coupée au-delà de 80 m.
- **Rembobinage allégé (`plugin.cpp`) :** construction une seule fois au début du rembobinage d'une liste plate `g_active` ne contenant que les entités réellement existantes (véhicules d'abord), élimination des doubles parcours et recherches dans `std::map` à chaque image, saut des appels `SET_ENTITY_COORDS`/`ROTATION` quand une entité figée n'a pas bougé (< 1 cm / 0,005 rad), et mesure directe du temps d'application (`apply X.XX ms`).

### Problèmes rencontrés & limites connues
- **Textures étirées sur PNJ frappés** (remappage LOD partiel trop permissif — corrigé en `v0.5.1`).
- **PNJ forcé de tomber/se relever au relâchement** même encore presque debout (corrigé en `v0.5.1`).
- **Munitions / grenades / balles non rembobinées** (ajouté en `v0.5.1`).
- **Toujours hors périmètre :** étincelles/débris GPU, lumière au sol des explosions, objets cassés en morceaux, sons à l'envers.

### Vérification / Mesures
- Compilation MSVC Release (`/W4 /WX`) : **0 erreur, 0 avertissement** ; **5/5 tests hors jeu réussis**.
- **Mesures réelles en jeu (`ViceHook.log`, session du 24/12 00:56–01:04) :**
  - **Stabilité :** 0 plantage sur toute la session (explosions, voitures, combats inclus).
  - **Handles :** plafond 400 dépassé sans blocage (`338/1850`, `+602` handles créés au total).
  - **Performances :** enregistrement `0,53 – 1,00 ms/image` ; rembobinage `apply 0,76 – 3,67 ms/image` (contre jusqu'à 9 ms avant).
  - **Réparation véhicules :** santé carrosserie lue et restaurée étape par étape (`0.45 -> 0.46 -> 0.54 -> 0.75 -> 0.93 -> 1.00`), distinction `old dents kept` / `dents too` active.
  - **Explosions :** `2 explosions undone` confirmées à l'envers.

---

## v0.4.0 — 2026-12-24
**Statut :** ✅ Testé en jeu (partiel : feu/passants vérifiés ; crash survenu pendant un test Molotov)

### Ajouts
- Rejeu réel de la **boule de feu et de la fumée** à l'envers : ajout des appels moteur de fin d'image d'un nuage (`0x50E1E20`, `0x5125A50`, `0x51259D0`) et enregistrement des bornes d'IDs de particules (`+0x3DC` / `+0x3E4`).
- Gestion des **chutes interrompues** (`keepFalls` / `playFalls`) : si le joueur relâche en plein milieu d'une chute, la fin de la chute enregistrée continue avant que le passant ne se relève.
- Conversion debout/allongé (`standUp`) à l'enregistrement des corps en ragdoll pour éviter que les passants ranimés ne s'enfoncent dans le sol.
- **Trains** à l'envers (pilotage des vitesses sur rail) et **effacement des marques** de brûlé/sang au passage du moment de l'explosion ou de la mort *(codés, non encore validés en jeu)*.
- Touche de rechargement à chaud configurée sur **P** (pratique pour clavier 60 %).

### Corrections
- Un petit rembobinage après une mort laisse désormais la personne morte au sol au lieu de la réanimer instantanément.
- Déplacement du passant à sa position debout *avant* `RESURRECT_PED` : plus de passants sous la carte lors des tests de masse (27 puis 29 morts).

### Problèmes rencontrés & limites connues
- **Crash non résolu (00:19:56)** : accès mémoire à `0x5A1` à `image+0x1FD4CFE`, ~1,5 s après le rembobinage d'un Molotov. Le désassemblage montre un déréférencement de `rbx` nul dans la boucle sur les entités attachées.
- **Saturation en jeu normal** (observée dans `ViceHook.log`) : `200/200` effets gardés en vie, `323/400` handles consommés en quelques minutes, `vehicle repaired, body 1 -> 1` en boucle, et jusqu'à `2 195` poses ignorées sur changement de LOD.
- **Non couverts :** étincelles et débris GPU, lumière au sol des explosions, objets cassés en morceaux, sons à l'envers.
- Une chute rejouée (`playFalls`) est figée sur son trajet et ne réagit pas aux collisions.

### Vérification / Mesures
- 5/5 tests hors jeu passent (`b.sh`).
- En jeu : boule de feu et fumée confirmées à l'envers, chutes confirmées, résurrections de masse sans enfoncement dans le sol.

---

## v0.3.0 — 2026-12-23
**Statut :** ✅ Testé en jeu

### Ajouts
- Module **explosions** (`explosions.cpp`) : gel des explosions actives pendant le rembobinage, annulation si retour avant naissance, reprise avec le temps restant sinon, arrêt de la secousse caméra.
- Suivi des **objets déplacés** (poubelles, caisses, etc.) dans un rayon de 60 m (`world::movedObjects`).
- Banc de test automatisé `RewindLab.asi` (`lab/lab.cpp`) piloté par `RewindLab.txt`.

### Corrections
- Contournement d'une incompatibilité MinHook sur une instruction AVX (`0x4AD8D90`) qui empêchait le module particules de s'accrocher au jeu.

### Problèmes rencontrés & limites connues
- Première passe en jeu : les particules étaient remises en mémoire mais disparaissaient à l'écran (étape de rendu sautée — corrigée en `v0.4.0`).
- Coût mesuré jusqu'à **9 ms/image** pendant le rembobinage.

---

## v0.2.0 — 2026-12-23
**Statut :** 🧪 Compilé hors jeu (puis intégré dans `v0.3.0`)

### Ajouts
- **Animations à l'envers** (`poses.cpp`) : enregistrement et réinjection des os des squelettes avec fondu doux (`ease`) au relâchement.
- **Particules CPU** (`particles.cpp`) : enregistrement des nuages et maintien en vie des effets terminés.
- **Dégâts véhicules** (`repairFor`) : distinction petit choc / gros choc pour ne réparer que ce que l'impact rembobiné a coûté.
- Rembobinage de l'heure du jeu, respect des entités figées par les missions, accès direct aux pools pour capter le trafic sans handle (plafonné à 400).

### Optimisations
- Étalement de l'enregistrement sur un budget de **1 ms/image** (contre 2 à 4 ms en V1).
- Vitesse de rembobinage passée de ×1,5 à **×1,0** ; délai de maintien **L3+R3** porté à 0,3 s.

---

## v0.1.0 — 2026-12-23
**Statut :** ✅ Testé en jeu

### Ajouts
- Première version jouable : historique de **15 secondes** (positions, rotations, vitesses déduites, santé, passagers, indice de recherche).
- Déclenchement manette (**L3 + R3**) et clavier (**Page Down**) avec surcouche visuelle (jauge + compteur).
- Résurrection basique des passants et réparation simple des voitures.
- Tests unitaires et simulateur hors jeu (`timeline_test`, `vhsim`).

### Problèmes rencontrés & limites connues
- Trafic sans handle manqué ; pas d'animations (glissement raide) ; pas de particules ni d'explosions ; passants ressuscités parfois enfoncés dans le sol.

---

## Archives

*(Aucune archive pour le moment — la première sera créée dans `docs/changelog/` dès que cette page dépassera 30 versions.)*
