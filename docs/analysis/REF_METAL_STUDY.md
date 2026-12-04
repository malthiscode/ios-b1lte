# Étude de la référence Metal (HakiOS) pour un Metal natif sur Mali-G76

Phase 1, lecture seule. Rédigé le 2026-12-04. Toute affirmation renvoie à un fichier:ligne ou à un commit ; ce qui
n'a pas pu être vérifié est dans « Questions ouvertes » (§9).

## 0. Ce qui a été étudié

| Dépôt | Chemin local | Commit exact | Date | Branche |
|---|---|---|---|---|
| hakios-metal | `references/hakios-metal` | `d36f329e2684a1968b7c1a0ceee1661472cb707a` | 2026-11-05 | main (352 commits) |
| hakios-xnu-kernel | `references/hakios-xnu-kernel` | `e72c3edd61e1fde30a1588fabdfb6c00b97b861e` | 2026-12-03 | `common` (HEAD, 2445 commits) |
| hakios-xnu-kernel, autres branches lues (historique seulement) | idem | `origin/gpu-redwood` `e10c46ac` (2026-12-02), `origin/mtk` `a9627984` (2026-11-10), commit isolé `a6f4bc38` (2026-11-04) | | |

Licences (vérifiées dans les fichiers) :

| Partie | Licence | Preuve |
|---|---|---|
| hakios-metal (cœur C++ `src/`, `include/`, plug-in `plugin/`) | MIT, « the HakiOS authors » | `hakios-metal/LICENSE`, `NOTICE` ; identique dans `components/metal/plugin/LICENSE` et `NOTICE` |
| Valeurs Adreno (opcodes PM4, registres, descripteurs) | tirées de Mesa (MIT), « values are facts » | `components/metal/plugin/NOTICE` |
| `HakiosMetalCA.m` (plug-in qui sert CoreAnimation) | `SPDX-License-Identifier: MIT` dans le fichier ; origine déclarée « vcvkk's plug-in (github.com/vcvkk/darwin-redwood …) at eb9fdf5 » ; « origin is marked "to verify" » | `components/metal/plugin/plugin/HakiosMetalCA.m:1-7,85` ; `hakios-metal/window-server/README.md:11-13` |
| Front end AIR→NIR (`tools/mesa/air/*.c`) | MIT (SPDX) | `components/metal/plugin/tools/mesa/air/air_to_nir.c` (en-tête), `components/metal/tools/mesa/air/air_metal.c` (en-tête) |
| Première génération `components/metal/src/metal_driver.m`, `metal_drv_test.m` … | pas d'en-tête ; à HEAD, `NOTICE.md` dit que ce qui vient de `userland/` garde la licence de HakiOS = **APSL-2.0** | `NOTICE.md:11-13`, `userland/LICENSE` (APSL 2.0) |
| La même chose au commit `a6f4bc38` (celui que notre port a vendoré) | **MIT** (« the user-space code in userland/src/ … is licensed under the MIT License ») | `git show a6f4bc38:LICENSE` |
| Pilotes noyau (`drivers/iokit/BoardGPU.cpp`, `drivers/board/adreno.c`, `MiniIOSurface.cpp`) | APSL-2.0 (dérivés de XNU) ; écrits d'après Linux msm/adreno, « written for xnu, not copied » | `NOTICE.md` (§ « Our work », § « Linux ») |
| Mesa 25.0.7 + patches (`air-*.patch`, `ir3-*.patch`, `freedreno-darwin.patch`) | MIT (Mesa) | `components/metal/plugin/tools/mk-mesa.sh:21-22` |
| Metal-on-Vulkan (AdrenoMetal, metal2vulkan) — abandonné | AdrenoMetal MIT ; metal2vulkan GPL-2.0-or-later OR LGPL-3.0-or-later | `git show a6f4bc38:THIRD_PARTY_LICENSES.md:24,48` ; retiré par `15b9ea9c` (gpu-redwood, 2026-12-01) |

## 1. En bref

- Il y a **deux générations** de Metal chez eux, et une troisième voie abandonnée :
  1. **Génération 1** (« Gallium ») : `components/metal/src/metal_driver.m` (ex-`hakiosmetal_air.m`, 9 082 lignes) +
     `libhakios-air.dylib` = Mesa Gallium (freedreno, **panfrost**, softpipe) + front end AIR→NIR. API C `rwa_*`
     (`components/metal/tools/mesa/air/air_metal.h:62-1472`). Plus construite pour iOS 27
     (`Documentation/metal-plugin.md`, § « The first generation »).
  2. **Génération 2** (« hakios-metal ») : cœur C++ qui écrit **lui-même** le flux PM4 de l'Adreno, sans Gallium
     (« without Mesa in between », `components/metal/plugin/README.md:10-12`), Mesa n'étant gardé que comme
     **compilateur** (front end AIR→NIR + ir3). Plug-in `HakiosMetalCA.m` (11 920 lignes). C'est elle qui dessine
     iOS 27.2 (Liquid Glass) à 60–82 i/s sur l'Adreno 642L (`Documentation/metal-plugin.md`, tableau « Speed »).
  3. **Metal sur Vulkan** (Turnip + AdrenoMetal + metal2vulkan) : essayé (`79c59e0`, 2026-11-03), puis retiré
     (`15b9ea9c`, 2026-12-01 : « hakios-metal is the one device »).
- **Notre port dérive de la génération 1, lignée Mali** : `userspace/metal/scion/SCION-COMMIT` =
  `a6f4bc38` (2026-11-04, « Merge s9/sileo-rom »), qui contient `66a64206` (2026-10-31, « starlte GPU: … and Metal
  through panfrost »). Détails §2.
- Ce qui est **générique et réutilisable sur Mali** : le front end AIR→NIR, l'objet `_MTLDevice` et tout le
  « contrat » Metal mesuré, la discipline « refuser à voix haute », les caches (disque, spécialisation, programmes),
  les pools mémoire, le fil d'attente/complétion, la gestion des fautes, l'outillage de test. Ce qui est **spécifique
  Adreno** : PM4/a6xx, GMEM/binning, UBWC, ir3, le pilote noyau msm-like (§5).

## 2. De quelle version dérive notre port

Vérifié par comparaison de fichiers (outil `diff`, nombre de lignes différentes) :

| Notre fichier (`userspace/metal/scion/`) | Référence à `a6f4bc38` | Écart |
|---|---|---|
| `hakios.drawable.h` | `userland/src/hakios.drawable.h` | 0 ligne |
| `air_metal.h` | `tools/mesa/air/air_metal.h` | 0 ligne |
| `hakiosdrawable.m` | `userland/src/hakiosdrawable.m` (637 l.) | 23 lignes (nous : 654 l.) |
| `metal_drv_test.m` | `userland/src/metal_drv_test.m` (7 737 l.) | 23 lignes |
| `hakiosmetal_air.m` (première copie, notre commit `214266f`, 7 702 l.) | `userland/src/hakiosmetal_air.m` (6 342 l.) | 1 430 lignes |
| `hakiosmetal_air.m` actuel (9 784 l.) | idem | 3 846 lignes |

- `a6f4bc38` n'est sur **aucune** branche distante du clone (`git branch -a --contains` vide) : c'est un commit de
  l'ancien dépôt « HakiOS » (arborescence `xnu/`, `devices/`, `userland/src/`), fusionné plus tard dans
  hakios-xnu-kernel. Il a pour ancêtre `66a64206` (Mali/panfrost) : `git merge-base --is-ancestor 66a64206 a6f4bc38` vrai.
- Le fichier amont a ensuite été renommé `redwoodmetal.m` → `hakiosmetal.m` (`b473b8b1`, 2026-11-12) →
  `metal_driver.m` (`2b4a113b`, 2026-11-13) → `components/metal/src/metal_driver.m` (`1b1d2056`, 2026-11-16).
- Donc : notre base = génération 1 (Gallium + `libhakiosair`), **avant** tout le travail iOS 27 / génération 2.
  Les 1 430 lignes d'écart de la première copie ne sont pas expliquées ici (§9).

## 3. Architecture de la référence

### 3.1 Comment Metal trouve un GPU non Apple

- Metal lit `MetalPluginName` / `MetalPluginClassName` sur le service `IOAcceleratorES`, ouvre
  `/System/Library/Extensions/<nom>.bundle`, instancie la classe et lui envoie `-initWithAcceleratorPort:`
  (`HakiosMetalCA.m:11-15`). Le noyau publie ces deux propriétés avec le boot-arg `metal=1` ; un processus peut
  les effacer pour revenir au rendu logiciel sans redémarrer (`drivers/iokit/MiniIOMobileFramebuffer.cpp:3232-3268`).
- La classe device hérite **directement** de la classe privée `_MTLDevice` (le symbole se lie parce que
  IOGPU.framework l'importe) ; `IOGPUMetalDevice` est inutilisable car son init ouvre l'accélérateur en type 1,
  refusé (`HakiosMetalCA.m:22-25`).
- Contrat de `MTLAddDevice`, mesuré : 4 méthodes (`-initWithAcceleratorPort:` non nil, `-featureProfile`,
  `-maxBufferLength` non nul, `-supportsVertexAmplificationCount:`) + conformité à `<MTLDeviceSPI>` (privé, 337
  méthodes) **ajoutée au runtime** par `class_addProtocol` ; sans elle, `abort()` (`HakiosMetalCA.m:26-32`).
- Les ivars d'Apple ne sont jamais décrits : on les trouve par nom avec `class_getInstanceVariable`
  (`HakiosMetalCA.m:33-34`).
- Pièges mesurés, chacun ayant tué un processus : descripteurs nil, sémaphore de 64 slots de `_MTLCommandBuffer`
  jamais rendue (65e `-commandBuffer` bloqué 4 min), `-endEncoding` qui doit appeler `super`,
  `-commitWithDeadline:` abstrait, `-[_MTLDevice compiler]` nil-stub, `-targetDeviceInfo` nil-stub déréférencé
  (`HakiosMetalCA.m:35-66`).
- `-featureProfile` = 1 (Apple1, Apple2, Common1) : 0 tue SpringBoard via MPS ; 2, 3, 10-12 font `abort` dans
  `initLimits` (`HakiosMetalCA.m:3390-3427`). `maxBufferLength` = 256 MiB (`:3454`),
  `maxThreadsPerThreadgroup` = 1024 (`:3660-3662`).
- **Règle « tout ce qui n'est pas servi refuse à voix haute »** : `-forwardInvocation:` (`hm_forward`,
  `HakiosMetalCA.m:348`, macro `HM_REFUSES_OUT_LOUD` `:370`) imprime sélecteur, classe, appelant ; 104 lignes
  `refused:` dans le fichier. Justification : 181 méthodes sur 563 de l'ancien plug-in répondaient nil en silence
  (`HakiosMetalCA.m:67-79`).
- Le device n'est montré par défaut qu'au serveur de fenêtres ; `metal_all=1` à tous, `metal_procs=NOM,…` à
  certains (`Documentation/metal-plugin.md`, « Only the window server is shown… » et « Other processes »).

### 3.2 Couche API (objets)

Classes du plug-in (`components/metal/plugin/plugin/HakiosMetalCA.m`) : `HakiosMetalDevice : _MTLDevice` (`:528`),
`HakiosMetalBuffer : _MTLResource` (`:539`), `HakiosMetalTexture` (`:564`), `HakiosMetalFence` (`:646`),
`HakiosMetalEvent <MTLSharedEvent>` (`:683`), `HakiosMetalHeap` (`:954`), `HakiosMetalArgumentEncoder` (`:970`),
réflexion (`:1264-1544`), `DepthStencilState`, `SamplerState`, `Compute/RenderPipelineState` (`:1966-2003`),
`CommandQueue : _MTLCommandQueue` (`:2047`), `CommandBuffer : _MTLCommandBuffer` (`:2062`),
`ParallelRenderCommandEncoder`, `Blit`, `Compute`, `RenderCommandEncoder : _MTLCommandEncoder` (`:2095-2137`).
Il n'y a pas de `_MTLRenderCommandEncoder` chez Apple, d'où la dérivation de `_MTLCommandEncoder` (`:56-65`).

En dessous, une API C (`include/hakios-metal/hakios_metal.h`, ~170 fonctions `hakios_metal_*`) sur le cœur C++ :
`gpu.hpp` (transport), `command.hpp` (queue, command buffer, blits, pools), `compute.hpp`, `render.hpp`,
`texture.hpp`, `compiler.hpp`, `metallib.hpp`. Le plug-in « ne touche ni registre ni paquet »
(`HakiosMetalCA.m:16-18`). Le cœur se teste sans Objective-C contre un faux GPU (§3.12).

Modèle d'exécution : un encodeur **enregistre**, le command buffer exécute à `commit` dans l'ordre (gén. 1 :
`hakiosmetal_air.m`, en-tête « Ordering is Metal's, not Gallium's » ; gén. 2 : `command.hpp:1-12`).

### 3.3 Traduction des shaders

- Entrée : `-[_MTLFunction bitcodeData]` rend le module LLVM (enveloppe `0x0B17C0DE`) de la fonction ; Metal parse
  lui-même les `.metallib` (`HakiosMetalCA.m:44-49`, appel `:1818`, `:2450`). Pas de précompilé : la
  `MTLTargetDeviceArchitecture` est de type CPU 0, tout pipeline est compilé depuis l'AIR
  (`Documentation/metal-plugin.md`, « What iOS 27 asked », item 1).
- **Front end maison AIR→NIR** (C, MIT) : lecteur de bitcode propre + traducteur (`tools/mesa/air/air_bitcode.c`,
  `air_to_nir.c` 8 534 l., `air_intrinsics.c`, `nir_air.h`). Deux copies divergentes :
  `components/metal/tools/mesa/air/` (gén. 1, avec `air_metal.c` = la couche Gallium) et
  `components/metal/plugin/tools/mesa/air/` (gén. 2) — `diff -rq` les donne différentes.
- **Back end = Mesa** : NIR → ir3 (Mesa 25.0.7, `plugin/tools/mk-mesa.sh:21`), dans le processus, à la création du
  pipeline (`compiler.hpp:1-11`). Patches : `air-frontend.patch`, `air-ir3.patch`, `ir3-round-default.patch`,
  `ir3-shift-split.patch`, `ir3-ssbo-subdword.patch`, `freedreno-darwin.patch`, `darwin-sdk.patch`
  (`plugin/tools/mesa/`). Pas de compilateur propre au GPU, pas de TGSI dans la gén. 2.
- Gén. 1 : NIR → Gallium (`finalize_nir` du screen : ir3 pour freedreno, Bifrost pour panfrost, TGSI pour softpipe)
  (`air_metal.c:46-59`, et lignes « SOFTPIPE ONLY »).
- Couverture mesurée : QuartzCore iOS 27.2 : 39/39 vertex, 154/156 fragment, 8/54 kernels (46 = tile shaders)
  (`Documentation/metal-plugin.md`, « Finding what is not served ») ; balayage gén. 1 de 300 `.metallib` :
  24 369 fonctions compilées par ir3, 3 122 refusées, 15 crashs (`Documentation/metal-glass.md:333-348`).
- Fonctions spéciales traitées : constantes de fonction (`compiler.hpp:118-128`), fonctions visibles liées
  (`:173-176`), `[[stage_in]]` de compute (`:191-201`), argument buffers (`:48-64`), framebuffer fetch
  (`FB_SAMPLES`, `:151-152`), spécialisation des uber shaders sur les octets de contrôle (`:138-150`, `:163-167`),
  choix avec/sans préambule ir3 selon le spill (`:213-215`).

### 3.4 Mémoire

- Un `MTLBuffer` = un objet GEM du noyau : `kGemNew 0x42`, adresse GPU par `kGemInfo 0x43`
  (`MSM_INFO_GET_IOVA`), mappé côté CPU par `IOConnectMapMemory64` avec le handle comme type de mémoire client
  (`gpu.hpp:25-37`, `src/iokit_transport.cpp:42-50`). Mémoire **write-combined** (`kBoWriteCombined`,
  `gpu.hpp:99`) : `-didModifyRange:` n'a rien à faire (`hakiosmetal_air.m`, en-tête). Mémoire unifiée, **zéro copie**
  CPU↔GPU pour les buffers partagés.
- IOSurface → buffer GPU par l'ID de surface : requête maison `0x7e` (`gpu.hpp:36,58-62`) ; une seule `Bo` par
  surface, les **4 dernières gardées** après leur dernier usage (`command.hpp:69-74`, commit `3eafdc21`).
- Pages de l'appelant comme buffer (buffers « no-copy ») : `kHakiosHost 0x7c`, `kHakiosUserMemory 0x7b`
  (`drivers/iokit/BoardGPU.cpp:98-99`).
- Cohérence : le **noyau** vide le cache CPU des surfaces / pages hôte à chaque soumission, une fois par buffer, par
  seed de surface, et au plus tous les 16 ms (`BoardGPU.cpp:1743-1803`, `GPU_PUSH_AGAIN_MS` `:249`).
- Heaps : servis, **sans aliasing** (chaque ressource = une allocation ; placement heaps compris)
  (`HakiosMetalCA.m:945-953`).
- Stockage privé / memoryless : `Buffer::setGpuOnly`, contenu « discarded » non rechargé (`command.hpp:47-55`) ;
  attachements memoryless jamais stockés (`a3de859f`).
- Textures : linéaires au format `fdl6_layout` de Mesa (pitch `align(width*cpp, 64*cpp)`, `README.md:20`) ; UBWC
  (compression Adreno) pour RGBA8/BGRA8 échantillonnées, et cibles de rendu avec `metal_ubwc_rt=1` (`fbf1406`,
  `068b0ade`).
- `currentAllocatedSize` compté (`gpu.hpp:190-192`).

### 3.5 Soumission

- Le command buffer accumule un flux PM4 (`pm4::Stream`). À `commit` : fermeture de la passe, `waitMemWrites` +
  `waitForIdle` en queue de flux (« every command buffer ends with the GPU idle »), découpe en runs ≤ 2^20 mots
  (`pm4::ibRuns`), ≤ 128 IB par soumission, copie dans un BO de commandes recyclé, puis `kGemSubmit 0x46` avec la
  liste des BO lus/écrits (`src/command.cpp:818-865`).
- Une file Metal = une submit queue du noyau (`kSubmitQueueNew 0x4a`, `gpu.hpp:206-208`) ; les fences d'une file
  sont distribuées dans l'ordre de commit sous le verrou de la file (`command.cpp:845`).
- Noyau : copie des descripteurs, attente si l'écran recopie une surface que la soumission écrit (≤ 30 ms), équité
  entre clients `gpu_fair_ms` (seul backboardd n'attend pas), vidage de cache, puis `hakios_gpu_submit` dans
  **un seul anneau** sans préemption (`BoardGPU.cpp:1685-1860`, commentaire `gpu_fair_ms` `:255-260`).
- Enregistrement différé optionnel (`metal_defer=1`) : un fil de la file encode à la place du fil appelant
  (40 µs → ~5 µs par draw côté appelant) (`HakiosMetalCA.m:6589-6597`, commit `5974ea9`).

### 3.6 Synchronisation

- **MTLFence** : no-op, car tout est déjà sérialisé (encodeurs dans l'ordre, buffers dans l'ordre de commit, chaque
  passe vide ses écritures) (`HakiosMetalCA.m:642-645`).
- **MTLEvent / MTLSharedEvent** : une valeur 64 bits **côté CPU** ; le signal s'applique à la complétion du buffer,
  une attente retient le buffer hors du GPU jusqu'à la valeur (file série `_deferred`, tous les buffers suivants
  passent derrière pour garder l'ordre) (`HakiosMetalCA.m:678-822`, `:6715-6737`, `:8608-8650`). Pas de handle
  inter-processus (`newSharedEventHandle` → nil, `:810-814`). Le GPU ne touche jamais l'événement.
- Complétion : un fil « waiter » par file attend chaque fence (`kWaitFence 0x47`), délai 5 s, lance les handlers
  dans l'ordre de commit, au QoS user-interactive (`command.cpp:867-930`, `kPatienceNs` `:19`, commit `529d602e`).
- `waitUntilCompleted`, `waitUntilScheduled` (`a84c96de`), `cpuPrep`/`cpuFini` par buffer (`gpu.hpp:223-225`).
- Barrières mémoire / `useResource` : no-op (`HakiosMetalCA.m:9820-9825`).
- Noyau : `IOSurfaceLock` attend le GPU (commit `8aa0667c`).

### 3.7 Présentation

- Les drawables de `CAMetalLayer` et la page d'affichage du serveur de fenêtres sont des textures sur IOSurface
  (`-newTextureWithDescriptor:iosurface:plane:`, `HakiosMetalCA.m:5167-5360`), y compris plans YCbCr et rotation
  faite par le moteur 2D au commit (`:5212-5231`, `:8604-8606`).
- `-presentDrawable:` = handler de **complétion** (pas « scheduled ») qui envoie `-present` : sinon image à moitié
  résolue (`HakiosMetalCA.m:8965-8988`). `atTime:` / `afterMinimumDuration:` ignorent le temps (`:8990-9000`).
- L'écran : `MiniIOMobileFramebuffer` recopie la surface vers le panneau sur CPU, avec mise à l'échelle 828×1792 →
  1080×2400, ~11 ms/image, plafond ~92 i/s (`Documentation/metal-plugin.md`, « 120 Hz ») ; puis « frames shown by
  address » (scanout direct d'une surface plein écran, `8aa0667c`). Pas de vsync côté plug-in.

### 3.8 Interface noyau (IOUserClient)

Service `HakiosGPU`, `IOServiceOpen` type 0, chaque requête = `IOConnectCallStructMethod(selector = numéro msm_drm,
struct entrée = sortie)` (`src/iokit_transport.cpp:22-40,67-81`). Table (`drivers/iokit/BoardGPU.cpp:84-102`) :

| Sélecteur | Requête | Rôle |
|---|---|---|
| 0x09 | DRM_GEM_CLOSE | libérer un BO |
| 0x40 / 0x41 | MSM_GET_PARAM / SET_PARAM | chip id, GMEM, **FAULTS** (resets), timestamp… (`gpu.hpp:80-103`) |
| 0x42 / 0x43 | GEM_NEW / GEM_INFO | allouer, adresse GPU |
| 0x44 / 0x45 | GEM_CPU_PREP / FINI | attendre que le GPU ait fini un BO |
| 0x46 | GEM_SUBMIT | soumettre (≤ 128 cmds, ≤ 8192 BO, `:229,243`) |
| 0x47 | WAIT_FENCE | attendre une fence |
| 0x48, 0x4a-0x4c | MADVISE, SUBMITQUEUE_NEW/CLOSE/QUERY | files, fautes par client |
| 0x7b / 0x7c | maison | pages utilisateur comme buffer (userptr, no-copy) |
| 0x7d | maison | temps de travail du cœur 3D |
| 0x7e | maison | IOSurface comme buffer |
| 0x7f | maison | pixels vers le panneau (tests) |
| type mémoire client = handle | `clientMemoryForType` | mmap du BO (`:2044`) |

C'est exactement l'ABI de Linux msm : Mesa freedreno l'utilise via un faux libdrm (`tools/mesa/darwin-drm`).

### 3.9 Fautes GPU et reset

- **Pas d'interruption** : l'attente lit le mot de fence toutes les 200 µs (`BoardGPU.cpp:248,279-317`,
  `adreno.c:3711`). L'en-tête le dit : « Not here yet: interrupts » (`BoardGPU.cpp:22-23`).
- Attente ≥ 1 s sans réponse → rapport (`hakios_gpu_report`) puis, avec `gpu_recover=1`, **reset de la moitié GX**
  (arrêt SQE, keep-alive GMU, halte bus, reset 100 µs, redémarrage étapes 20-21) ; les soumissions en vol sont
  « données comme faites » (`adreno.c:3884-3939`). Sans le boot-arg, plus rien n'est attendu de la session.
  Anneau plein = même traitement (`BoardGPU.cpp:1849-1860`).
- Côté utilisateur : `FAULTS` lu avant/après ; une fence passée après un reset = buffer en erreur « given up by a
  reset » ; un timeout sans reset = buffer **mis en quarantaine** (sa mémoire n'est jamais réutilisée)
  (`command.cpp:885-912`, commit `ea329fcb`).
- SMMU : fautes enregistrées sans interruption (`adreno.c:1209`). Outil : `probe --recover` provoque un blocage et
  vérifie la reprise (`d969b01`, 2026-10-28).
- Puce inconnue refusée par nom plutôt que de la bloquer (`hakios_metal_chip_known`, `src/c_api.cpp:266`).

### 3.10 Caches de pipelines et de shaders

- **Cache disque des étages compilés** : `HAKIOS_METAL_CACHE=DIR` (+ `HAKIOS_METAL_CACHE_SEED` en lecture seule,
  livré dans l'image) ; clé = hash (bitcode, constantes, IBO_BASE, octets connus) + génération du compilateur ;
  format « HMCS » relu avec bornes (`src/compiler.cpp:1536-1612`) ; purge des autres générations
  (`stageCachePrune`, `:1857`). Rapatriement du cache du téléphone vers l'image suivante :
  `darwin/tools/metal-cache-pull.sh`.
- `compileStageCached` : la version cache seule, utilisable sur le chemin d'un draw qui ne doit pas compiler
  (`compiler.hpp:155-157`).
- Traductions NIR gardées par module (`air_to_nir_kept`, `compiler.cpp:387-430`).
- Programmes résidents par file (`programBuffer`, `command.hpp:530`) et dans le command buffer
  (`programAddress`, `:458`).
- Spécialisation asynchrone des uber shaders (3 files de compilation, le draw utilise l'uber shader en attendant)
  (`4e723721`, `1ed4bc4c`, `5a6f7917`).

### 3.11 Mode dégradé

- `gpu=0` (défaut) : CoreAnimation reste en rendu logiciel ; propriétés du plug-in effaçables à chaud
  (`MiniIOMobileFramebuffer.cpp:3232-3240`).
- Le device existe même sans GPU et refuse alors de créer des pipelines (gén. 1, en-tête de `hakiosmetal_air.m` :
  « a device that refuses to be created at all would take Metal's whole discovery down »).
- Gén. 1 : softpipe (`RWA_SOFTWARE=1`, `rwa_software=1`) comme GPU logiciel, utilisé sous QEMU
  (`Documentation/metal-glass.md:146-200`).
- `skipRefused` : un travail refusé est sauté, le reste du buffer s'exécute (comme le pilote Apple qui ne valide
  rien) (`command.hpp:137-147`, plug-in `:7040` sauf mode strict).
- Profil de fonctionnalités et Tier d'argument buffers modulables par processus (`metal_profile=`, `metal_argbuf=`,
  `HakiosMetalCA.m:3398-3452`).

### 3.12 Tests et mesures

- `make test` : tests C++ contre un **faux GPU** qui interprète les paquets PM4 aussi strictement que le CP (parité,
  dépassement, opcode inconnu, adresse hors BO = faute) et vérifie chaque dispatch/draw ; 61 « jumeaux mutés »
  (`README.md:21,26`) ; `make tsan` / `make asan` (`Makefile:1-12`) ; 290 tests (`6021ed4b`). Fichiers :
  `plugin/tests/{a6xx,c_api,ca_paths,command,compiler,compute,kernel,link,metallib,pm4,render,texture,ubwc}_test.cpp`.
- `check-a6xx.py` : 1 652 constantes comparées aux en-têtes générés par Mesa (`README.md:17`).
- Fixtures : noyaux maison en ir3 texte et en AIR (`tools/kernels/*.ll`), régénérés octet pour octet par Mesa
  (`README.md:22`).
- Sur le téléphone : `hakios-metal-probe` (étapes, `--bisect` par interrupteur de registre, `--recover`,
  `--metallib FILE FUNC`) ; comparaison contre l'exécution LLVM sur hôte (`kernelref.py` / `cpuref.py`) avec hash
  de buffer (`README.md:34-46`).
- **Comparaison d'images** : `glassref.m` enregistre les pipelines QuartzCore dessinés par un GPU Apple (Mac),
  `glasscase.c` les rejoue et mesure l'écart pixel par pixel (`components/metal/tools/air/glasscase.c:1-9`).
- Balayages : `sweep` (toutes les fonctions d'une bibliothèque, refus classés), `ir3sweep.sh`, `softpipesweep.sh`,
  `memcheck.sh` (valgrind) (`Documentation/metal-glass.md:201-222,281-331`).
- Benchmarks : `metal_fps=1|timeline|draws|sample`, `rc.jobs.fps`, `darwin/tools/frames.py`, horodatage
  `CP_ALWAYS_ON_COUNTER` par passe et par draw (`command.hpp:148-168`).

## 4. Diagramme de séquence (génération 2, un rendu de bout en bout)

```mermaid
sequenceDiagram
    autonumber
    participant App as App / backboardd (CoreAnimation)
    participant MTL as Metal.framework
    participant PI as HakiosMetalCA.m (plug-in)
    participant CORE as libhakios-metal (C++)
    participant CC as Front end AIR→NIR + ir3 (Mesa)
    participant K as Noyau HakiosGPU (BoardGPU.cpp, adreno.c)
    participant GPU as Adreno
    participant FB as MiniIOMobileFramebuffer

    App->>MTL: MTLCreateSystemDefaultDevice()
    MTL->>K: lit MetalPluginName/ClassName sur IOAcceleratorES (metal=1)
    MTL->>PI: charge HakiosMetal.bundle, -initWithAcceleratorPort:
    PI->>CORE: hakios_metal_open()
    CORE->>K: IOServiceOpen("HakiosGPU", 0) ; GET_PARAM 0x40 (chip id)
    App->>MTL: newRenderPipelineStateWithDescriptor:
    MTL->>PI: (surchargé) -newRenderPipelineState…
    PI->>MTL: -[_MTLFunction bitcodeData]
    PI->>CORE: hakios_metal_program_new_bitcode(_constants/_linked)
    CORE->>CORE: cache disque HAKIOS_METAL_CACHE ?
    alt absent du cache
        CORE->>CC: AIR→NIR, lowering, ir3 (compilateur du fil)
        CC-->>CORE: Stage (code ir3 + layout)
        CORE->>CORE: render::link, écrit le cache
    end
    Note over PI,CC: uber shader : spécialisation en arrière-plan (3 files), draw avec l'uber shader en attendant
    App->>PI: newTextureWithDescriptor:iosurface: (page d'écran / drawable)
    PI->>CORE: hakios_metal_texture_new_iosurface → surfaceBuffer (4 gardées)
    CORE->>K: 0x7e (IOSurface → BO) si pas déjà tenue
    App->>PI: commandBuffer, renderCommandEncoderWithDescriptor:
    App->>PI: setVertexBytes: (arène 64 Ko), drawPrimitives:
    PI->>CORE: hakios_metal_cb_draw* (éventuellement sur le fil différé)
    CORE->>CORE: PM4 : registres dédupliqués, groupes CP_SET_DRAW_STATE, GMEM ou sysmem
    App->>PI: endEncoding ; presentDrawable: (handler de complétion)
    App->>PI: commit
    opt attente d'un MTLEvent pas encore atteint
        PI->>PI: retenu sur la file série _deferred
    end
    PI->>CORE: hakios_metal_cb_commit
    CORE->>CORE: closePass, WFI, découpe en IB ≤ 2^20 mots, copie dans BO de commandes recyclé
    CORE->>K: GEM_SUBMIT 0x46 (BO lus/écrits)
    K->>K: attend la copie écran de la surface, vide le cache CPU, équité gpu_fair_ms
    K->>GPU: CP_INDIRECT_BUFFER dans l'anneau → fence
    CORE->>K: (fil waiter) WAIT_FENCE 0x47, ≤ 5 s
    K->>GPU: lit le mot de fence toutes les 200 µs
    GPU-->>K: fence atteinte
    K-->>CORE: 0 (ou ETIMEDOUT → reset si gpu_recover=1)
    CORE->>CORE: FAULTS a-t-il augmenté ? (sinon erreur / quarantaine)
    CORE-->>PI: callback de complétion (ordre de commit)
    PI->>PI: signale les MTLEvent, handlers Metal, -present du drawable
    App->>FB: swap de la surface (IOMobileFramebuffer)
    FB->>FB: copie CPU mise à l'échelle, ou scanout par adresse (fb_flip)
```

## 5. Historique daté

### 5.1 hakios-metal (2026-10-12 → 2026-11-05)

| Date | Commit | Avancée |
|---|---|---|
| 10-12 | `a110ab6` | l'Adreno démarre et remplit une image vue au panneau |
| 10-19 | `70bee16` | 255 shaders Apple dessinent, pixel identique (gén. 1, sur Gallium) |
| 10-27 | `62f74c6`, `a57908f` | device Metal qui existe (`metal=1`), buffers, bibliothèques `.metallib` |
| 10-27 | `9006143`, `2dad6d7` | naissance du cœur C++ hakios-metal ; buffers, command buffers, blits par le GPU |
| 10-28 | `80f36d0` | compilateur dans le pilote : AIR→NIR→ir3 dans le processus, hôte et téléphone |
| 10-28 | `d969b01` | `probe --recover` : blocage provoqué, reprise vérifiée |
| 10-29 | `2ec5290`, `5b7a33e`, `b6c76bc` | premier draw (passe sysmem) mesuré pixel par pixel sur le téléphone |
| 10-29 | `e6399f7`, `61295ce`, `f3b3a75`, `5f0b0de`, `c19821e` | vertex descriptor, indexé + restart + instances, passes partagées, profondeur, 8 cibles |
| 10-30 | `789918a`, `e1bab48`, `6a8cc4e`, `a07f3a9`, `40e8101` | programmes > cache d'instructions, 3D, cube, culling mesuré, draws indirects |
| 10-31 | `95cc000`, `c38a0ff` | dual-source blending ; ASTC HDR, PVRTC décodé sur CPU |
| 10-31 | `5ff1c8a`, `6706d6c`, `9991fb8` | passes en GMEM ; choix GMEM/sysmem par coût mesuré ; binning matériel |
| 11-01 | `870552a`, `fbf1406` | état de passe/programme répété omis, pools ; textures UBWC |
| 11-03 | `5974ea9` | enregistrement différé par un fil de la file |
| 11-03 | `79c59e0` | Metal sur Vulkan dessine le serveur de fenêtres (voie abandonnée ensuite) |
| 11-05 | `d36f329` | « Moved » : développement dans le dépôt noyau |

### 5.2 hakios-xnu-kernel (2026-11-11 → 2026-12-03)

Le détail du plug-in vit sur `origin/gpu-redwood` et `appstore-ios27-wip` ; `common` l'a reçu en partie par le
commit écrasé `8aa0667c` via la fusion `67441619` (2026-11-30).

| Date | Commit | Avancée |
|---|---|---|
| 11-11 | `2ed46f0c`, `e5711aa2`, `3fd37744` | hakios-metal importé avec son histoire ; `HakiosMetalCA.m` ; le serveur de fenêtres d'iOS 27 dessiné par l'Adreno |
| 11-11 | `d0a7ab4a`, `625a7806` | `air.get_read_sampler`, `llvm.umax` ; plage de constantes hors page chargée au lieu de refusée |
| 11-12 | `29e1664f`, `4e723721`, `5a6f7917` | un compilateur ir3 par fil ; variantes en 3 files ; spécialisation en dizaines de ms |
| 11-12 | `5c7defe7`, `243acf85`, `6f5c7f7a` | arène 64 Ko pour `setBytes` ; flux qui gardent leur mémoire |
| 11-12 | `974c82ec`, `0e890a01`, `a3de859f` | barrière de fetch façon turnip ; chemins CA coupés au masque ; memoryless non stockés |
| 11-13 | `3eafdc21`, `1ed4bc4c`, `068b0ade`, `4d86b443` | 4 surfaces gardées ; spécialisation sur octets de contrôle ; UBWC en cible ; placement heaps |
| 11-13/16 | `2b4a113b` → `1b1d2056` | gén. 1 renommée `metal_driver.m`, regroupée dans `components/metal` |
| 11-15 | `98d1908e`, `7cedce2f`, `d0714a62`, `b6168144`, `bfc06894` | gén. 1 : indirects, tessellation en grille, état raster, VFT, pas de rasterization rate maps |
| 11-16 | `6021ed4b`, `f5d98b6d` | gén. 2 dans `components/metal/plugin` (290 tests) |
| 11-17/19 | `16254b65`, `fc83e188`, `0afd3499`, `d502c6c7`, `7a9ecefe` | noyau : attentes bornées, TLB SMMU, IB > 2^20 refusé, un vidage par BO, refus journalisés |
| 11-18 | `ea329fcb`, `d7170b7f`, `b38d5c99`, `e6585602` | quarantaine sur timeout ; durée de vie file/buffers ; lecteur de bitcode borné |
| 11-29 | `8aa0667c` | (écrasé) frames par adresse, Maps en GMEM, groupes d'état, MSAA/profondeur en GMEM (Maps 34 → 14 ms) |
| 11-30 | `22e6af71`, `608f9439`, `80dfcc2e` | texture lue quelle que soit l'usage, un plan de surface ; cache par utilisateur ; indices de ressources par constantes |
| 12-01 | `0cd34060` → `044aa095` | groupes statiques introduits puis **désactivés** (le CP perd des draws) |
| 12-01 | `a84c96de`, `10f0f6d8`\*, `15b9ea9c`\* | widgets sur GPU, `waitUntilScheduled` ; README « What is served now » ; Metal-on-Vulkan retiré (\* gpu-redwood seulement) |
| 12-03 | `529d602e` | fil de complétion au QoS user-interactive (350 ms de complétions retardées auparavant) |

### 5.3 Lignée Mali dans la référence (utile pour nous)

| Date | Commit | Contenu |
|---|---|---|
| 10-31 | `66a64206` (starlte, S9 Exynos 9810, Mali-G72) | allocateur d'adresses GPU 32 Mo–4 Go par granules de 64 Ko comme Linux panfrost l'attend ; code hors lignes de 16 Mo ; Metal via **Gallium panfrost** car panvk 25.0.7 refuse v6 / donne Vulkan 1.0 ; « Nothing has run on the phone » |
| 11-06 | `3f31f342` (`origin/mtk`, Infinix X6826B, Helio G85, Mali-G52 = Bifrost) | `docs/metal-x6826b-plan.md` : la Mali dessine CoreAnimation assez vite (92–96 % des images < 18 ms) mais faux ; la « breakcore » disparaît en mode totalement synchrone (`rwm_async=0 rwm_finish=1`) → bug dans le chemin asynchrone (réutilisation pendant que le GPU lit) ; patch `air-panfrost.patch` (UBO tous poussés, `pushubo=0` pour bissecter) |

## 6. Spécifique Adreno vs générique

| Élément | Adreno seulement | Générique / transposable Mali | Licence |
|---|---|---|---|
| `pm4.hpp`, `a6xx.hpp`, `render.cpp` (registres, CP_*), `fake_gpu.cpp` (interpréteur PM4) | oui | l'**idée** du faux GPU strict et des jumeaux mutés | MIT |
| GMEM/sysmem, binning VSC, autotune par coût, `ca_paths.c` (masque de chemins en bandes) | GMEM/binning oui (Mali tuile toujours en matériel) | l'autotune par temps mesuré, le découpage de `path_blit` aux zones utiles (`ca_paths.c`) | MIT |
| UBWC (`ubwc_test.cpp`, `texture.cpp`) | oui | équivalent Mali = AFBC (à concevoir) | MIT |
| Compilateur : ir3 + patches `ir3-*` | oui | **front end AIR→NIR** et ses tests, cache disque, spécialisation par octets de contrôle, compilateur par fil | MIT (front end), Mesa MIT |
| `gpu.hpp` + `iokit_transport.cpp` (ABI msm) | numéros msm | le **découpage Transport** (seule classe qui connaît IOKit) | MIT |
| `command.hpp/.cpp` (files, fences, waiter, quarantaine, pools, slabs, arènes) | WFI/CP_* | presque tout | MIT |
| `HakiosMetalCA.m` (objets Metal, contrat `_MTLDevice`, refus à voix haute, events, heaps, présentation) | appels `hakios_metal_*` | **tout le savoir sur Metal.framework** | MIT, origine « to verify » |
| Gén. 1 `metal_driver.m` + `air_metal.c` (Gallium) | freedreno | déjà multi-écran : panfrost, softpipe (`air_metal.c:46-59`) — c'est notre base | APSL-2.0 à HEAD / MIT à `a6f4bc38` (§9) |
| Noyau `BoardGPU.cpp`, `adreno.c` | bring-up GMU/SQE/zap, reset GX | l'ABI, vidage de cache par seed, `shownReading`, `gpu_fair_ms`, FAULTS, quarantaine | APSL-2.0 |
| Outils : `glassref`/`glasscase`, `sweep`, `memcheck.sh`, `kernelref.py`, `cpuref.py` | `ir3sweep` | tout le reste | MIT / APSL selon dossier (§9) |

## 7. Couverture Metal de la référence (base de notre FEATURE_MATRIX)

Gén. 2 (`HakiosMetalCA.m` + cœur) sauf mention. S = supporté, P = partiel, A = absent/refusé.

| Fonctionnalité | État | Preuve |
|---|---|---|
| Découverte du device, `_MTLDevice`, `MTLDeviceSPI` | S | `HakiosMetalCA.m:11-34` |
| Familles GPU | P : Apple1, Apple2, Common1 (profil 1) ; Apple3-5/Metal3 par boot-arg | `:3390-3427`, `8aa0667c` |
| Buffers partagés / privés / memoryless | S (privé = GPU-only, memoryless non stocké) | `command.hpp:47-55`, `a3de859f` |
| Buffers no-copy (pages de l'appelant) | S | `BoardGPU.cpp:98-99`, `dbcd09f2` |
| Heaps (y c. placement) | P : pas d'aliasing | `HakiosMetalCA.m:945-953` |
| Textures 2D, mipmaps, 1D, tableaux 1D/2D, cube, tableaux cube | S | README `10f0f6d8` « What is served now » |
| Textures 3D | P : un niveau | idem |
| MSAA | P : 2 (4 avec `metal_max_samples=4`) ; pas de sample mask ni interpolation par échantillon | idem |
| Profondeur / stencil | S : Depth32Float, Depth32Float_Stencil8 | idem |
| Compression : ASTC (LDR/HDR) | S ; PVRTC décodé sur CPU | `c38a0ff` |
| Formats XR (étendu) | P : servis en BGRA8 ou half | `8aa0667c`, `HakiosMetalCA.m:3467` |
| Textures IOSurface (y c. multi-plans, YCbCr) | S | `HakiosMetalCA.m:5167-5360` |
| Texture sur buffer | S | `hakios_metal_texture_new_buffer` (`hakios_metal.h`) |
| Partage de texture inter-processus | A | `HakiosMetalCA.m:6131-6135` |
| Compute : dispatch, `dispatchThreads` partiel, indirect | S | `command.hpp:95-105` |
| Mémoire threadgroup | S | `04de1ec`, `hakios_metal_cb_set_threadgroup_length_at` |
| Render : jusqu'à 8 cibles, blending, dual-source | S | README `10f0f6d8` |
| Draws indexés, restart, instances, base instance, indirects | S (indirects : pas de run enregistré) | idem, `hakios_metal.h:490-538` |
| Lignes, points, culling, winding | S | `8508d24`, `a07f3a9` |
| Visibility results (occlusion) | S | `HakiosMetalCA.m:7329,10948` |
| Encodeur de rendu parallèle | S | `HakiosMetalCA.m:2095`, `command.hpp:132-136` |
| Blits : copy/fill buffer, copy texture (moteur 2D), generateMipmaps | S | `command.hpp:93-125` |
| Framebuffer fetch / blending programmable | S (ordre raster en sysmem) | `metal-plugin.md` « Other processes » |
| Argument buffers | P : Tier1 (Tier2 par boot-arg), pas d'imbrication, pas d'ICB | `HakiosMetalCA.m:3430-3452`, `:963-969` |
| Constantes de fonction, fonctions liées/visibles | S | `compiler.hpp:118-128,173-176` |
| Visible function tables | P (gén. 1 `b6168144`) | `metal-glass.md`, « What stays open » |
| Indirect command buffers | A | README `10f0f6d8` « Still refused » |
| Mesh / object shaders | A | `HakiosMetalCA.m:11688-11700` |
| Tessellation | A en gén. 2 ; P en gén. 1 (grille fixe N=8) | README `10f0f6d8` ; `metal-glass.md` « Tessellation without a tessellator » |
| Tile shaders / imageblocks | A (`supportsTileShaders` NO) | `metal-plugin.md` ; `HakiosMetalCA.m:11765-11771` |
| Ray tracing | A | `HakiosMetalCA.m:7571-7575` |
| Rasterization rate maps | A | `bfc06894` (gén. 1) ; aucune mention en gén. 2 |
| Vertex amplification | A (≤ 1) | `HakiosMetalCA.m:3460` |
| Binary archives, counter sample buffers, timestamps GPU | A/P : pas de méthode servie (refus par forward) ; `GPUStartTime/EndTime` = temps hôte | `grep` vide ; `HakiosMetalCA.m:7158-7166` |
| MTLFence | P : no-op (ordre déjà total) | `HakiosMetalCA.m:642-645` |
| MTLEvent / MTLSharedEvent | P : CPU, pas de handle inter-processus | `:678-822` |
| Barrières mémoire, `useResource` | P : no-op | `:9820-9825` |
| `presentDrawable` | P : à la complétion, temps ignoré | `:8965-9000` |
| Simdgroup ops / matrices | P : `ballot` en noyaux de test ; matrices 8×8 en gén. 1, jamais exécutées sur GPU | `tools/kernels/ballot_id.ll` ; `metal-glass.md` « What stays open » |
| MetalPerformanceShaders | P : MPS se charge avec Apple2 (gén. 1 « Paravirtual device ») | `HakiosMetalCA.m:3392-3397`, `metal-glass.md:52` |

## 8. Optimisations de performance présentes

| Optimisation | Preuve | Gain mesuré (d'après le commit ou la doc) |
|---|---|---|
| Arène 64 Ko par command buffer pour `set*Bytes` (pool de 32) | `5c7defe7` | buffers créés : 520–546 → 40–45 par 2 s ; ~1 ms par buffer évité |
| Morceaux (`Piece`) d'un slab pour tables de draw au lieu d'un BO par draw | `command.hpp:426-437,531-534` | ~200 µs/draw de requêtes noyau évités (probe 9r) ; 40 µs/draw de création de slab |
| BO de commandes et mémoire de flux recyclés | `command.cpp:17-18,804-816,846` | — |
| Flux, passes et ombres de registres qui gardent leur mémoire | `243acf85`, `6f5c7f7a`, `command.hpp:421-425` | `madvise` = 8–13 % du temps des draws avant |
| Déduplication des registres (table à adressage ouvert) | `command.hpp:289-335` | « most of a draw's 20 us » venait de `unordered_map` |
| Programme et état de passe répétés omis ; groupes `CP_SET_DRAW_STATE` en GMEM | `870552a`, `command.hpp:361-380`, `8aa0667c` | — (groupes statiques ensuite désactivés, `044aa095`) |
| Programmes résidents par file, comparaison échantillonnée (1 mot sur 64) | `command.hpp:448-458,526-530` | uber shader 124 Ko non recopié ; 7–10 µs/draw de comparaison évités |
| Un compilateur ir3 par fil, sans verrou | `29e1664f`, `compiler.cpp:117-148` | buffers jusqu'à 5 s bloqués avant |
| Spécialisation asynchrone sur 3 files ; draw avec l'uber shader en attendant | `4e723721` | — |
| Spécialisation limitée aux octets de contrôle ; passes NIR précoces | `1ed4bc4c`, `5a6f7917` | 1,3–6 s → ~0,3 s ; `ir3_finalize_nir` 494–706 → 12 ms |
| Choix préambule/sans préambule selon spill | `compiler.hpp:213-215` | draw 6,6 → 2,6 ms (`fixed_frag_lph_cpf`) |
| Cache disque d'étages, semence dans l'image | `compiler.cpp:1536-1612`, `metal-cache-pull.sh` | 66–103 compilations au démarrage évitées |
| Enregistrement différé (fil de la file) | `5974ea9` | 40 → ~5 µs/draw sur le fil de CA |
| Surfaces IOSurface gardées (4 dernières) | `3eafdc21` | plus d'attente image par image ; 51/57 → 66–82 i/s (`metal-plugin.md`) |
| GMEM vs sysmem par coût mesuré (autotune), binning, load/store conditionnels | `6706d6c`, `9991fb8`, `command.hpp:212-231,540-570` | passes SpringBoard 13–22 ms GMEM vs 17–31 sysmem |
| Memoryless non stockés, contenus « discarded » non rechargés | `a3de859f`, `command.hpp:47-55` | 18 Mo/image ; 23 Mo de rechargements Maps évités |
| Chemins CA coupés au masque utile | `0e890a01`, `ca_paths.c` | 81 de 94 ms de la passe principale venaient de là |
| Lectures des buffers CA par `memcpy` depuis la mémoire WC | `metal-plugin.md` « Where the time went » item 2 | — |
| Fil de complétion au QoS user-interactive | `529d602e` | jusqu'à 350 ms de complétions retardées avant |
| Noyau : un vidage de cache par BO et par soumission, par seed, ≥ 16 ms | `d502c6c7`, `BoardGPU.cpp:249,1757-1803` | 4 ms = 8 Mo/soumission (2,4 Go/s) avant |
| Noyau : équité `gpu_fair_ms` (le serveur de fenêtres passe devant) | `BoardGPU.cpp:255-260` | Maps 60,5 → 65,2 (commentaire `adreno.c:3669`) |
| Noyau : buffers rendus gardés pour la prochaine taille identique | `8aa0667c` | — |

Absent : pas d'IRQ GPU (attente par sondage 200 µs), un seul anneau sans préemption, pas de fences GPU
inter-files (tout est sérialisé côté CPU), pas d'aliasing de heap.

## 9. Questions ouvertes

1. **Licence de notre base** : à `a6f4bc38`, `userland/src/` est MIT (notre `LICENSE.scion-hakios`) ; à HEAD,
   `NOTICE.md` classe ce qui vient de `userland/` en APSL-2.0. Le passage n'a pas été daté ici ; la version MIT
   vendorée reste-t-elle MIT ? À faire trancher par le propriétaire.
2. **Origine de `HakiosMetalCA.m`** : MIT dans l'en-tête, mais « to verify » dans `window-server/README.md`.
   Si on reprend du code (et pas seulement des idées), vérifier le dépôt vcvkk/darwin-redwood `eb9fdf5`.
3. Les **1 430 lignes** d'écart entre notre première copie de `hakiosmetal_air.m` (`214266f`) et `a6f4bc38` :
   modifications locales antérieures à `214266f`, ou autre commit amont ? Non déterminé (l'autre agent qui étudie
   notre port devrait le dire).
4. Le README « What is served now » (`10f0f6d8`) et le retrait de Metal-on-Vulkan (`15b9ea9c`) sont sur
   `gpu-redwood`, **pas** dans `common@e72c3edd` ; le tableau §7 s'appuie donc en partie sur une branche.
5. Le bug « asynchrone » de la Mali (`docs/metal-x6826b-plan.md`, mtk) a-t-il été trouvé ? Aucun commit lu ne le
   dit.
6. `66a64206` : « Nothing has run on the phone » pour le S9 ; aucune preuve lue d'un Metal sur Mali-G72 ou G76
   qui fonctionne dans la référence. Le X6826B (G52) a, lui, dessiné CoreAnimation (mais faux).
7. Les chiffres de performance sont ceux de la référence (Adreno 642L, Snapdragon 778G) ; aucun n'est transposable
   tel quel au Mali-G76 MP12.
8. Les groupes statiques ont fait « perdre des draws » au CP (`044aa095`) : cause racine non documentée.
