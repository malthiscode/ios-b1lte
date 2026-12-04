# Audit phase 1 : pile GPU (Metal / GLES / CPU) et outillage PC

Date : 2026-12-04. Analyse en lecture seule du worktree `beyond2lte-ios-refactor` (HEAD `f0458c7`), de `~/Developer/s10-port/b1l-tools/`, de l'arbre de build `~/Developer/s10-port/build-mesa/` et des notes de suivi `~/Port iOS 26 to S10/docs/`. Aucun build, aucun accès au téléphone.

Convention : `fichier:ligne` est relatif à la racine du dépôt, sauf `b1l-tools/…` (= `~/Developer/s10-port/b1l-tools/…`) et `build-mesa/…` (= `~/Developer/s10-port/build-mesa/…`).

---

## 1. Carte des fichiers GPU et rôle

### 1.1 Noyau (`xnu-overlay/`, copié dans `xnu/`)

| Fichier | Lignes | Rôle |
|---|---|---|
| `xnu-overlay/bsd/dev/b2l_mali_core.c` | 2349 | Cœur matériel Mali (dérivé de HakiOS `hakios.mali.c`) : 9 étapes de démarrage (PMU, reset, cœurs, job d'essai en mode identité puis via tables), tables de pages GPU (AS0 unique), allocateur d'adresses GPU, file de jobs + thread « the Mali's jobs », attente fin de job (polling ou IRQ INTID 320), reset sur faute, diagnostic de faute, gouverneur DVFS (mort, voir §6), sysctls `kern.hakios.*`. |
| `xnu-overlay/bsd/dev/hakios.mali_va.h` | 153 | Allocateur d'adresses GPU 32 Mo–4 Go par granules de 64 Ko (bitmap), zone « petits » < 1 Go / « gros » au-dessus. |
| `xnu-overlay/iokit/Kernel/arm/B2LMaliService.cpp` | 1109 | Service IOKit `HakiosMali` + `HakiosMaliUserClient` : ABI « panfrost DRM » (sélecteurs 0x09, 0x40–0x48) + sélecteurs maison 0x7c–0x7f ; BO, import d'IOSurface, purge mémoire (MADVISE), nettoyage de cache des surfaces, `HakiosMaliDrawn()` utilisée par l'affichage. |
| `xnu-overlay/iokit/Kernel/arm/B2LMali.h` | 103 | Registres Mali (offsets panfrost/kbase), utilisés par la sonde précoce de `B2LCPU.cpp`. |
| `xnu-overlay/iokit/Kernel/arm/B2LMetalAccel.cpp` | 79 | Service `IOAcceleratorES` publié pour Metal.framework : propriétés `MetalPluginName`/`MetalPluginClassName` (bundle `B2LMetalv169` ou `B2LMetalV3`), repli CPU après 3 démarrages de backboardd. |
| `xnu-overlay/iokit/Kernel/arm/B2LSurface.cpp/.h` | 1375/92 | IOSurface maison (`IOCoreSurfaceRoot`, user client, traps lock/unlock), table globale d'ID (4096), surfaces « scan-out » contiguës WC pour backboardd, champs de suivi cache/GPU (`maliSeq`, `cpuUses`…). |
| `xnu-overlay/iokit/Kernel/arm/B2LFramebuffer.cpp` | 1306 | `AppleCLCD`/IOMobileFramebuffer : swap (copie CPU ou zéro-copie en reprogrammant l'IDMA du DECON), vsync logiciel 60 Hz, attente GPU avant affichage. |
| `xnu-overlay/iokit/Kernel/arm/B2LBlit.h` | — | Blit/blend/scaling bornés (vérifient tailles source/destination). |
| `xnu-overlay/iokit/Kernel/arm/B2LCPU.cpp:606-630, 728-787, 873` | — | DVFS GPU (requête ACPM fixe ~650 MHz), **seconde** mise en route du Mali (sonde G1/G2a/G2b), appel `hakios_mali_init()`. |
| `xnu/iokit/Kernel/arm/B2LBattery.h:409,475` | — | Ligne « fps_log » qui lit `hakios_mali_second()`. |
| `xnu/osfmk/arm64/sleh.c:3137-3176` | — | Routage IRQ Mali JOB (INTID 320) vers `b2l_mali_job_irq()`. |
| `xnu-overlay/bsd/kern/b2l_userspace_seed.h:150-186` | — | Publication des bibliothèques de SYSTEM vers `/usr/local/lib/<set>/` et `/System/Library/Extensions/B2LMetal*.bundle`. |
| `xnu-overlay/bsd/kern/b2l_exec_graphics_diag.h` | — | Injection `DYLD_INSERT_LIBRARIES` (GLES backboardd `b2l_gl=1`, test Metal dans weatherd, app Metal dans VoiceMemos, GL dans GeometryJump), compteur de démarrages de backboardd. |
| `patches/0104-…`, `patches/0107-…` | — | Ajout des 3 fichiers au build XNU (`bsd/conf/files`, `iokit/conf/files`). |

### 1.2 Espace utilisateur

| Fichier | Lignes | Rôle |
|---|---|---|
| `userspace/metal/scion/hakiosmetal_air.m` | 9784 | **Pilote Metal** (`HakiosMetalDevice` sous-classe de `_MTLDevice`, buffers, textures, encodeurs render/compute/blit, argument encoders, heaps, shared events…). Ce n'est **pas** le traducteur AIR→NIR : il charge `libhakiosair.dylib` par `dlopen` et appelle le contrat `rwa_*` (`hakiosmetal_air.m:724-788`). |
| `userspace/metal/scion/hakiosdrawable.m` + `hakios.drawable.h` | 654/201 | `newTextureWithDescriptor:iosurface:plane:` : texture Metal sur IOSurface (drawables CAMetalLayer, compositeur de backboardd). |
| `userspace/metal/scion/air_metal.h` | 1313 | Copie du contrat `rwa_*` (l'original est dans Mesa). |
| `userspace/metal/scion/metal_drv_test.m` | 7750 | Banc de test du pilote (construit en `libb2l-metal-drvtest.dylib`). |
| `userspace/metal/b2l_metal_plugin.m` | 119 | Bundle `B2LMetalv<N>` : `B2LMetalUIDevice` (filtre par nom de processus, lit `kern.bootargs`), au-dessus de libhakiosmetal. |
| `userspace/metal/B2LMetal.m` + `b2l_metal_core.c` + `hakios_metal.h` + `hakios_metallib.c` | 1683/479/554/220 | Ancien plug-in M1/M2 `B2LMetalV3` (« ne montre de device à personne », chemin CPU) et cœur Metal M2 intégré à libOSMesa. |
| `userspace/metal/b2l_metal_test.m`, `b2l_metal_suite.m`, `b2l_metal_app.m` | 673/1103/250 | Test à chaque boot (weatherd), app de test Metal (VoiceMemos), ancienne app M6a. |
| `userspace/mesa/air-b2l/apply.py` | 4410 | 82 sections `B1L-xxxx` de remplacement de texte dans Mesa (traducteur AIR `air_to_nir.c`, `air_metal.c`, panfrost, Bifrost). |
| `userspace/mesa/hakios-drm/hakios.drm.c` + `xf86drm.h` | 683 | « libdrm » : ioctl DRM → `IOConnectCallStructMethod` sur `HakiosMali` ; mmap → `IOConnectMapMemory64` ; fences à partir des numéros de job. |
| `userspace/mesa/b2l-bicomp.c` | 180 | Outil hôte : compile un shader via Bifrost (tests `test-air-0353.py`). |
| `userspace/b2l_accel_gles.c` | 260 | Patch de QuartzCore (adresses 23G90) pour mettre backboardd sur EAGL/GLES (désactivé par défaut, `b2l_gl=1`). |
| `userspace/b2l_eagl_app.m` | 412 | GLES pour apps (CAEAGLLayer → anneau de 3 IOSurfaces), injecté dans GeometryJump. |
| **Hors dépôt** : `~/Developer/s10-port/ref-scion/hackios-xnu-kernel/tools/mesa/air/` (≈ 28 600 lignes) et `tools/mesa/*.patch`, `userland/src/eagl.c`… | — | Source réelle du traducteur AIR→NIR, des patchs Mesa de base et du pont EAGL (copiés par `scripts/build-mesa.sh:25-30` et `scripts/build-gl.sh:10-15`). |

### 1.3 Tests GPU (hôte Mac)

`tests/test-air-0352.py`, `test-air-0353.py` (traducteur/Bifrost, dépendent de `build-mesa`), `test-surface-flush.py` (logique `flushBeforeJob` extraite du source), `test-eagl-present.py`, `test_blit_scaled.py`, `test_surface_properties.py`. **Aucun** test de `HakiosMaliUserClient::externalMethod`, de `hakios.mali_va.h` ni des tables de pages.

---

## 2. Diagramme de séquence (Metal, chemin nominal `b2l_metal_ui=1`)

```mermaid
sequenceDiagram
    autonumber
    participant App as App / backboardd (QuartzCore)
    participant MTL as Metal.framework
    participant Plug as B2LMetalv169.bundle<br/>(b2l_metal_plugin.m)
    participant Drv as libhakiosmetal<br/>(hakiosmetal_air.m)
    participant Air as libhakiosair (Mesa)<br/>air_to_nir + air_metal.c + panfrost/Bifrost
    participant Drm as hakios.drm.c
    participant UC as HakiosMaliUserClient<br/>(B2LMaliService.cpp)
    participant Core as b2l_mali_core.c<br/>(file + thread jobs)
    participant GPU as Mali-G76 (JS0/JS1, AS0)
    participant FB as AppleCLCD (B2LFramebuffer.cpp)
    participant DPU as DECON / panneau

    App->>MTL: MTLCreateSystemDefaultDevice()
    MTL->>MTL: IOServiceMatching("IOAcceleratorES") → MetalPluginName (B2LMetalAccel.cpp:56)
    MTL->>Plug: dlopen /System/Library/Extensions/B2LMetalv169.bundle, -initWithAcceleratorPort:
    Plug->>Plug: filtre getprogname()/kern.bootargs (b2l_metal_plugin.m:83-99)
    Plug->>Drv: [super initWithAcceleratorPort:]
    Drv->>Air: dlopen libhakiosair, rwa_device_open (hakiosmetal_air.m:724-788)
    Air->>Drm: drmOpen("panfrost")
    Drm->>UC: IOServiceOpen("HakiosMali"), GET_PARAM (0x44)
    App->>Drv: newLibrary(metallib AIR) / newRenderPipelineState
    Drv->>Air: rwa_render_create (verrou Mesa relâché pendant AIR→NIR, :682-695)
    Air->>Air: AIR (LLVM bitcode) → NIR → Bifrost (cache disque Mesa)
    App->>Drv: nextDrawable → newTextureWithDescriptor:iosurface:plane:
    Drv->>Drm: rwa_texture_from_surface → drmPrimeFDToHandle(ID IOSurface)
    Drm->>UC: 0x7e kHakiosMaliSurface
    UC->>Core: newBuffer: hakios_mali_address + hakios_mali_map par page 4 Ko
    App->>Drv: encodeurs (enregistrés), commit
    Drv->>Air: rwa_render_draw/clear, rwa_flush_fence (hakiosmetal_air.m:6412)
    Air->>Drm: panfrost batch → SUBMIT
    Drm->>UC: 0x40 kPanfrostSubmit (jc, bo_handles)
    UC->>UC: flushBeforeJob (cache CPU des IOSurfaces) (B2LMaliService.cpp:910-923)
    UC->>Core: hakios_mali_enqueue → seq (renvoyé dans jc)
    Core->>GPU: thread worker: JS_HEAD_NEXT/AFFINITY/CONFIG/COMMAND (b2l_mali_core.c:1773-1793)
    GPU-->>Core: JOB_INT_RAWSTAT (polling 200 µs puis siestes, IRQ 320 si mali_irq≠0)
    Core-->>Core: faute/timeout 1 s → describe_address + gpu_reset (b2l_mali_core.c:1796-1820)
    App->>Drv: waitUntilCompleted
    Drv->>Air: rwa_fence_wait (2 s) (hakiosmetal_air.m:6662)
    Air->>UC: 0x41 WAIT_BO / 0x7d kHakiosMaliWait → hakios_mali_wait
    App->>FB: IOMobileFramebuffer SwapEnd (sél. 5, record 0x588)
    FB->>UC: HakiosMaliDrawn(surface, 100 ms) (B2LFramebuffer.cpp:696)
    alt surface scan-out contiguë et couvrante
        FB->>DPU: b2l_zc_show: IDMA base + UPDATE_REQ (B2LFramebuffer.cpp:997-1030)
    else
        FB->>DPU: b2l_blit / b2l_blit_scaled CPU vers la mémoire panneau (B2LFramebuffer.cpp:716-731)
    end
    FB-->>App: notification vsync type 5 (minuterie logicielle 16,667 ms, :449-467)
```

### 2.1 Voie GLES / EAGL (Mesa via libOSMesa)

- **Apps** : le noyau injecte `/usr/local/lib/b2l-gl-v14/libb2l-gl-app.dylib` dans **une seule** app codée en dur, `GeometryJump` (`b2l_exec_graphics_diag.h:150-170`). `eagl.c` (Scion, hors dépôt) + `b2l_eagl_app.m` → `libOSMesa.8.dylib` de `b2l-gl-v9` (panfrost) → `hakios.drm.c` → même `HakiosMali`. Présentation : copie GPU retournée dans l'une de 3 IOSurfaces (`b2l_eagl_app.m:10-14`), puis `glFinish` à chaque present (« shortcut », même endroit).
- **backboardd** : `b2l_accel_gles.c` (patch de `CA::WindowServer::AccelServer::renderer()` aux adresses 23G90) — désactivé par défaut (`b2l_exec_graphics_diag.h:76-84`, `b2l_gl=0`).

### 2.2 Mode dégradé CPU

- `b2l_metal_ui=0`, ou automatiquement au **3e démarrage de backboardd** (`b2l_exec_graphics_diag.h:242-252` → `B2LMetalAccel.cpp:70-79`) : `MetalPluginName=B2LMetalV3`, plug-in `B2LMetal.m` qui renvoie un device seulement si `B2L_METAL_TEST` est défini (`B2LMetal.m:1612`). QuartzCore n'a donc pas de device et utilise son moteur logiciel ; l'affichage passe par la même copie/zero-copy.
- Le filtre du bundle v169 refuse aussi le device à SpringBoard, chronod, iconservicesagent, WidgetRenderer, SBRendererService, WebKit.GPU (`b2l_metal_plugin.m:53-55`) : ces processus restent en rendu CPU.
- `RWA_CPU_FALLBACK` (softpipe) n'existe que sur macOS (`b2l_metal_plugin.m:60`) et son code Mesa **n'est pas dans le dépôt** (voir §8, C1).

---

## 3. Couches et interfaces actuelles

| Interface | Côté appelant | Côté appelé | Forme |
|---|---|---|---|
| Découverte Metal | Metal.framework | `IOAcceleratorES` | propriétés IORegistry `MetalPluginName`, `MetalPluginClassName` (`B2LMetalAccel.cpp:56-58`) |
| Plug-in → pilote | `B2LMetalUIDevice` | `HakiosMetalDevice` | héritage ObjC, lien par install name `/usr/local/lib/<set>/libhakiosmetal.dylib` (`build-metal-scion.sh:36-37`) |
| Pilote → Mesa | `hakiosmetal_air.m` | `libhakiosair` | ~45 symboles `rwa_*` résolus par `dlsym` (`hakiosmetal_air.m:729-788`) ; chemin `/redwood/lib/` réécrit par `sed` au build (`build-metal-scion.sh:16-18`) |
| Mesa → noyau | `hakios.drm.c` | `HakiosMaliUserClient::externalMethod` | sélecteur = numéro d'ioctl DRM, structure in/out identique (`B2LMaliService.cpp:100-190`) |
| mmap des BO | `IOConnectMapMemory64(type=handle)` | `clientMemoryForType` | type = handle (`B2LMaliService.cpp:779-809`) |
| Service → cœur | `B2LMaliService.cpp` | `b2l_mali_core.c` | fonctions C `hakios_mali_*` (`B2LMaliService.cpp:69-82`) |
| Affichage ↔ GPU | `AppleCLCD::swap` | `HakiosMaliDrawn`, `maliSeq` | attente du dernier job de la surface (`B2LMaliService.cpp:355-383`) |
| Diagnostic | tous | `kern.hakios.say`, `kern.hakios.mali_failures`… | sysctls (`b2l_mali_core.c:300-445`) |

Sélecteurs `HakiosMaliUserClient` : 0x09 GEM_CLOSE, 0x40 SUBMIT, 0x41 WAIT_BO, 0x42 CREATE_BO, 0x43 MMAP_BO, 0x44 GET_PARAM, 0x45 GET_BO_OFFSET, 0x48 MADVISE, 0x7c SurfaceSeq, 0x7d Wait(seq), 0x7e Surface→BO, 0x7f Show. `in_syncs`/`out_sync` de SUBMIT sont ignorés ; seul le bit `PANFROST_JD_REQ_FS` des `requirements` est lu (`B2LMaliService.cpp:925`).

Matériel utilisé : un seul espace d'adressage (AS0) pour tous les processus (`b2l_mali_core.c:1336-1340`), JS0 = fragment, JS1 = le reste (`b2l_mali_core.c:543, 1464`), un job à la fois de bout en bout (`b2l_mali_core.c:1773-1828`), `JS_CONFIG` = flush L2 début+fin (`b2l_mali_core.c:551`), MMU IRQ jamais utilisée (fautes vues via JOB_INT fail ou timeout 1 s), DVFS : requête ACPM unique au boot (`B2LCPU.cpp:618`).

---

## 4. Couverture Metal

Sources : code `hakiosmetal_air.m`, `~/Port iOS 26 to S10/docs/acceleration-gpu.md` §2-4 (B1L-0267 : 43 OK / 1 échec / 1 sauté), `metal-progress.md`.

| Statut | Fonction | Preuve |
|---|---|---|
| Supporté | Device, file, command buffers, handlers, `MTLSharedEvent` | acceleration-gpu.md §2 ; `HakiosMetalSharedEvent` `hakiosmetal_air.m:1442` |
| Supporté | Buffers shared/private (64 Mo), blit copy/fill, buffer↔texture | `HakiosMetalBlitEncoder` `:8927` ; doc §2 |
| Supporté | Compute : dispatch, threadgroup memory, atomiques | `dispatchThreads:` `:8702` ; doc §2 |
| Supporté | Rendu : clear, vertex descriptor, indexé+instancié, blend, viewport/scissor, depth/stencil, MSAA 4x + resolve, MRT, framebuffer fetch | doc §2 (B1L-0264..0266) |
| Supporté | Textures sur IOSurface, drawables `CAMetalLayer` | `hakiosdrawable.m` ; metal-progress M5 |
| Supporté | Heaps (`HakiosMetalHeap` `:1523-1686`), argument buffers **via encodeur seulement** | en-tête `:68-74` |
| Partiel | Familles GPU : profil Apple2 (« profil 1 ») ; Apple5 dit oui à MPSCore seul (macOS) | metal-progress (0332) ; `:1825-1841` |
| Partiel | `newBufferWithBytesNoCopy` répond par une copie ; textures sur buffer = copies vivantes | acceleration-gpu.md §5 |
| Partiel | Sampler inline : biais de LOD ignoré | `apply.py:412-416` (B1L-0082) |
| Partiel | Buffer `device` à offset non fetchable refusé ; argument buffer non écrit par encodeur refusé | en-tête `:68-80` |
| Partiel | Cibles « tournées » refusées → patch de QuartzCore dans backboardd | `:9671-9715` |
| Partiel | Formats : ASTC LDR seulement (0352), BGR10A2 → BGRA8 (B1L-0459, **non versionné**), BGRA10_XR (550) absent | metal-progress 0332/0352 ; `build-mesa/…/air_metal.c:1001` |
| Partiel | Residency sets, `insertSplit`, barrières de file : no-op | `:9719-9735` |
| Partiel | Binary archives / pipeline caches : refusés (arch « B2L ») ; cache de shaders Mesa par processus | `B2LMetal.m` B1L-0047 ; acceleration-gpu.md §4.7 |
| Partiel | Traducteur AIR : refuse `phi` de struct/pointeurs | mémoire projet « Shaders RenderBox » (0187) — à revérifier |
| Absent | Indirect command buffers (`nil`), `executeCommandsInBuffer` refusé | `:3648-3660`, `:8030-8036`, `:8815-8821` |
| Absent | `newFence` (`nil`) | `:3499` |
| Absent | Acceleration structures (`nil`), mesh shaders, rasterization rate maps, counters | `:3679-3700` ; aucun `drawMeshThreadgroups`/`newRasterizationRateMap` |
| Absent | Tessellation (`drawPatches` → refus) | `:7960-8010` |
| Absent | Sparse (`supportsPlacementSparse` NO, `sparseBufferTier` 0) | `:9738-9741` |

---

## 5. Performance : goulots connus et preuves

Mesures (ui-perf.md, B1L-0384/0385) : calculatrice 17,6 i/s, verre 9,6 i/s ; ~195 (calculatrice) à ~320 (pages verre) passes/image ; ~230 µs de GPU par passe à « 650 MHz » → 45-62 ms/image. Le noyau ne coûte que ~4 µs par job ; les trous GPU viennent de backboardd qui n'a rien envoyé (0385).

| # | Goulot | Preuve | Commentaire |
|---|---|---|---|
| P1 | Nombre de passes par image (flou/verre) | ui-perf.md « Depuis 0384 » | Levier principal ; côté libhakiosmetal/Mesa. |
| P2 | Un seul job à la fois, vertex/tiler et fragment jamais en recouvrement | `b2l_mali_core.c:1773-1828` (job lock tenu jusqu'à la fin), worker unique `:1946-2040` | `JS_HEAD_NEXT` n'est jamais pré-rempli pendant qu'un job tourne. |
| P3 | Flush+invalidate L2 au début **et** à la fin de chaque job | `JS_CONFIG` `b2l_mali_core.c:551` | Suite 4 de ui-perf.md non faite. |
| P4 | Contexte Gallium unique par processus derrière un mutex global ; `finish` complet sous ce verrou | `hakiosmetal_air.m:640-695`, `:5998`, `:6679-6681` | Verrou tenu jusqu'à 18,3 s pendant la création de pipelines (acceleration-gpu.md §5). |
| P5 | Copie CPU vers le panneau quand le zéro-copie échoue (17 Mo/image) | `B2LFramebuffer.cpp:716-731` ; commentaires `B2LSurface.cpp:96-99` (~65 ms), `b2l_mali_core.c:186-188` (150-350 ms) | Dépend de la réserve contiguë (B1L-0297). |
| P6 | Mapping d'un BO : un verrou + un `FlushPoC` de 8 octets **par page de 4 Ko** | `B2LMaliService.cpp:541-547` → `b2l_mali_core.c:1587-1595`, `:839-841` | 36 Mo = 9216 tours ; mesuré par la ligne `B2L CREATE` (B1L-0300) mais chiffres non relevés ici. |
| P7 | Chaque libération = 2 balayages de 4096 entrées de diagnostic + `AS UPDATE` complet sous `mali_job_lock` (attend le job en cours) | `b2l_mali_core.c:1698-1729` | Coût de diagnostic sur un chemin chaud. |
| P8 | Swap synchrone : attente jusqu'à 100 ms par couche, polling 200 µs sur `MALI_SEQ_PENDING` | `B2LFramebuffer.cpp:696`, `B2LMaliService.cpp:356-383` | |
| P9 | DVFS figé au boot (pas d'adaptation charge/trames) ; gouverneur du cœur mort | `B2LCPU.cpp:618` ; `b2l_mali_core.c:269, 297, 1102, 1932` | Fréquence réelle incertaine (650 vs ~676 MHz, voir §9). |
| P10 | Instrumentation permanente sur chaque appel IOKit et submit | `B2LCallTimer` `B2LMaliService.cpp:815`, `b2l_perf_note` `:927`, `b2l_create_note` `:574-608` | Coût faible unitaire mais systématique. |
| P11 | vsync logiciel (minuterie réarmée après le callback → dérive) | `B2LFramebuffer.cpp:310-315, 449-467` | Pas de TE matériel. |
| P12 | Compilation : `newLibraryWithSource` 5,2 s ; traduction AIR par processus | acceleration-gpu.md §5 | |

---

## 6. Robustesse du pilote (validation des entrées)

### 6.1 Ce qui est validé

- `externalMethod` : `structureInputSize <= sizeof(union)`, copie dans un tampon local mis à zéro (`B2LMaliService.cpp:834-842`) ; sortie copiée seulement si la taille de sortie suffit (`:1019-1022`).
- Handles : `buffer()` borne `1..MALI_BUFFERS` (`:484`) ; MADVISE/GEM_CLOSE/WAIT_BO bornent aussi (`:855, 993, 1006`).
- CREATE_BO : taille ≠ 0 et ≤ 256 Mo (`:619`) ; HEAP limité à 16 Mo réels (`:622-624`).
- GPU VA : `mali_va_alloc/free` refusent taille 0, débordement de zone, double libération (`hakios.mali_va.h`) ; `map_page` refuse VA ≥ 2^35 et PA non gérée par le noyau (`b2l_mali_core.c:814-828`).
- Attente : timeout plafonné à 10 s (`b2l_mali_core.c:2087-2089`).
- IOSurface : dimensions ≤ 16384, `bytesPerElement ≤ 64`, alloc ≤ 256 Mo, total câblé ≤ 512 Mo, plans ≤ 20, `end` calculé en 64 bits (`B2LSurface.cpp:408-486, 846`).
- Swap : taille d'enregistrement exacte (iOS), blits bornés par tailles source/destination (`B2LBlit.h:16-24, 40-48, 90-103`).
- Libération sûre vis-à-vis du GPU : unmap + `AS UPDATE` **avant** `release()` (`B2LMaliService.cpp:502-505`, `b2l_mali_core.c:1698-1729`).

### 6.2 Problèmes (avec preuve)

| ID | Problème | Preuve | Risque |
|---|---|---|---|
| R1 | Aucun contrôle d'accès + **un seul AS GPU** : tout processus ouvre `HakiosMali`, importe **n'importe quelle** IOSurface par son ID global (0x7e), peut la mapper en RW (`clientMemoryForType`) et soumettre une chaîne de jobs qui lit/écrit tout BO de tout client | `B2LMaliService.cpp:32-33, 686-746, 779-809` ; `b2l_mali_core.c:1336-1340` ; IDs séquentiels `B2LSurface.cpp:194-210` | Lecture/écriture inter-processus (pas de corruption mémoire noyau : la MMU GPU ne voit que des pages remises par le noyau). |
| R2 | Job arbitraire (boucle, adresse invalide) : gel GPU 1 s puis reset global, pour tous les clients | `b2l_mali_core.c:1794-1820` | DoS. |
| R3 | SUBMIT : la liste `bo_handles` est lue **deux fois** par `copyin` (avant et après l'enfilement) → TOCTOU ; au-delà de 4096 handles, ignorés en silence ; `bo_handle_count` non validé | `B2LMaliService.cpp:910-944` | Buffers non suivis (`last_seq`) → peuvent être libérés pendant le job (faute GPU, pas de corruption), surface non nettoyée (image fausse). Double coût de copie. |
| R4 | 0x7f `kHakiosMaliShow` : `rowBytes` sans borne haute → `IOMallocData(rowBytes*height)` jusqu'à ~16 To demandés ; et le résultat est jeté (`MiniIOMobileFramebufferShow` est vide) | `B2LMaliService.cpp:63, 968-986` | Code mort exposé, pression mémoire. |
| R5 | 0x7c `kHakiosMaliSurfaceSeq` : n'importe quel client fixe `maliSeq` de n'importe quelle surface (ex. `~0` = « en cours ») → l'affichage attend 100 ms à chaque swap ; `wakeup(&surface->maliSeq)` après `Drop` | `B2LMaliService.cpp:951-967` ; aucun appelant dans le dépôt (grep 0x7c/SurfaceSeq vide) | DoS affichage ; interface morte. |
| R6 | Course `free()` : la table du client est retirée de `b2l_scan_tables` **sans** `gMaliLock`, puis `IODelete`, alors que `b2l_mali_purge` / `b2l_mali_mem_report` la parcourent sous `gMaliLock` et `hakios_mali_scan` sans verrou | `B2LMaliService.cpp:766-776` vs `:222-255`, `:1076-1109`, `:1033-1070` | Use-after-free possible (fenêtre étroite). |
| R7 | Verrou global `gMaliLock` tenu pendant des attentes GPU : `freeBuffer` attend jusqu'à 3 s par buffer, `clientClose` boucle sur 4096 buffers, `GEM_CLOSE`→unmap attend `mali_job_lock` (job en cours, jusqu'à 1 s) ; `copyin` sous ce verrou | `B2LMaliService.cpp:495, 751-757, 1003-1005, 914` | Tous les clients bloqués (latence d'image). |
| R8 | Buffer « gardé » (job non fini après 3 s) : `bzero` sans release → fuite de mémoire câblée, de VA GPU et de la référence de surface | `B2LMaliService.cpp:495-501` | Fuite volontaire, non comptée. |
| R9 | Surface scan-out libérée alors que le DECON lit encore son adresse physique (pas de retour à la mémoire panneau) | `B2LSurface.cpp:152-165` ; aucun reset de `b2l_zc_shown` | Le panneau peut afficher de la mémoire réutilisée. |
| R10 | Tas tiler : 128 Mo de VA, 16 Mo réels ; dépassement = faute → reset GPU (pas de croissance sur faute) | `B2LMaliService.cpp:192-196, 622-624` | Rendu perdu sur scènes lourdes. |
| R11 | Sysctls `CTLFLAG_ANYBODY` : `say` (injection de lignes « kept » dans le journal), `bind_cpu` (liaison de threads), `pac_watch`, `mali_user`, `mali_gl` ; `mali_failures` lisible par tous (adresses GPU) | `b2l_mali_core.c:313-314, 320-321, 378-379, 441-447` | Spam/falsification de journal ; diagnostic hors sujet dans le pilote GPU. |
| R12 | Lookup IOSurface par ID global sans vérification de propriétaire | `B2LSurface.cpp:970-981` | Même classe que R1 (à comparer au comportement réel d'iOS, §9). |
| R13 | `bytesPerElement` tronqué en `uint16_t` avant le test `> 64` | `B2LSurface.cpp:416, 422` | Valeur 65540 → 4 acceptée (sans danger mémoire, `end` reste cohérent). |
| R14 | Taille de plan par défaut calculée en 32 bits (`bytesPerRow * rows`) | `B2LSurface.cpp:465-466` | Débordement → taille de plan fausse renvoyée à l'utilisateur ; allocation reste bornée par `end`. |

---

## 7. Outillage PC

### 7.1 Scripts du dépôt (`scripts/`, 46 fichiers hors `.before-*`)

Les `.py` ont presque tous `argparse` (donc `--help`) ; les `.sh` ont `set -euo pipefail` mais **aucun** `--help`.

| Script | Rôle | État / problèmes |
|---|---|---|
| `build-mesa.sh` | Mesa 25.0.7 (panfrost+softpipe) pour iOS, libOSMesa + libhakiosair | Dépend de `$HOME/Developer/s10-port/ref-scion/hackios-xnu-kernel` **non épinglé** (`:12`, le commit n'est vérifié nulle part ; `SCION-COMMIT` = a6f4bc3 correspond aujourd'hui par hasard), PATH vers un env mamba (`:45`), `rm -rf src/compiler/air` + recopie à chaque build (`:28-31`) → **efface les modifs faites à la main dans l'arbre** (§8 C1). Bon : SHA-256 de l'archive (`:22`). |
| `build-metal-scion.sh` | libhakiosair/libhakiosmetal/tests/bundle `B2LMetal<set>` | `V` par défaut `b2l-metal-v7` (`:8`) alors que le noyau attend v169 ; dépend de la sortie de build-mesa ; `unsign-branches.py` + signature ad hoc. |
| `build-metal-macos.sh` | Même chose pour macOS | Copie quasi intégrale du précédent (Info.plist dupliqué `:27-42` vs `build-metal-scion.sh:38-53`). |
| `build-metal.sh` | Ancien plug-in M1/M2 `B2LMetalV2`/V3 | Historique (set v1/v5) ; toujours publié par le noyau (`b2l_userspace_seed.h:158-166`). |
| `build-gl.sh` | Pont EAGL + `b2l_accel_gles.c` (`libb2l-gl`) | Sources hors dépôt (Scion `userland/`), patch Python en ligne (`:17-37`). |
| `build-gl-app.sh` | `libb2l-gl-app` | Dépend implicitement de `build-gl` (`$O/src`, `$O/b2l-gl-v9` codé en dur `:17`). |
| `build-air-host.sh`, `build-bicomp.sh` | Outils hôte air2nir / Bifrost | `build-host-pan` n'est créé par **aucun** script (`build-bicomp.sh:8` ; seul un `meson-host-pan.log` existe dans build-mesa). |
| `build-kernel.sh` | Build XNU | Vérifie le commit XNU (`:10`) ; `KDKROOT`/`B2L_DEPSROOT` obligatoires. Bon. |
| `package-boot.py`, `prepare-*.py`, `stage-*.py`, `fetch-xnu.sh`, `prepare-xnu.sh`, `apply-board-patches.py` | Image BOOT, firmware, préparation XNU | OK (argparse) ; `.before-0395`, `.before-macos-m3` à côté. |
| `unsign-branches.py` | Retire BRAA des stubs arm64e | Utilisé par les builds Metal. |
| `extract-b2lmod.py`, `b2limg-to-png.py`, `decode-b2l-diag.py`, `b2l-log-region.py` | Décodage de diagnostics | OK. |
| `pull-b2l-log.py`, `pull-b2l-unified-logs.py` | Lecture des journaux par adb (TWRP) | Recouvrent partiellement `b1l-tools/b2l-usb.py log` / `usb-log.py`. |
| `test-*.sh` | Tests hôte | `test-arm64e.sh:10` dépend de l'env mamba. |
| `tests/test-ram-ranges.py:101` | — | Chemin absolu d'une **autre machine** (`/Users/orhuntx/…`) → test cassé ici. |

### 7.2 `b1l-tools/` (non versionné, 56 entrées + sous-dossiers)

| Script | Rôle | `set` | Problèmes |
|---|---|---|---|
| `b1l-build.sh` | Chaîne complète d'un build (mesa→libs→noyau→package→SYSTEM→BOOT) + statut | `-uo pipefail` (pas `-e`, volontaire) | Construit depuis `$S/beyond2lte-ios` et non le worktree (`:21`) ; KDK `KDK_26.5_25F71` codé en dur (`:58`) ; `mu-work-b1l-touch` et env mamba (`:62`) ; pas d'usage/`--help`, `N=$1; SET=$2` sans contrôle (`:15`) ; écrit dans `xnu/` (`:54-57`). |
| `flash-boot.sh` | Écriture BOOT gardée + relecture | `-e` seulement | Série adb `RF8M41AJVRX` et `sda14` en dur (`:3, 6`), variables non quotées. Gardes solides (modèle, partition, taille, montage, hash). |
| `flash-delta.sh` | Écrit les blocs 4 Mio différents, relu | `-euo` | `hash_device` copié dans `hash-device.sh` (`:24-31` vs `hash-device.sh:13-17`) ; bon usage de `ADB`/`B2L_SERIAL`. |
| `system-add-fast.sh` / `system-add-gl.sh` | Ajout d'un set à SYSTEM + delta-flash | `-euo` | ~70 % dupliqués ; `sda25`, 7340032000, série adb en dur ; `[ -d "$O" ]` échoue sans message (`:17`) ; `cd beyond2lte-ios` en dur (`:67`). |
| `flash-saved.sh` | Reflash d'un build sauvegardé | `-euo` | Série en dur (`:8`), `adb reboot` final. |
| `hash-device.sh`, `hash-image.py`, `pull-delta.sh`, `pull-chunked.sh`, `flash-chunked.sh`, `system-pull-changed.sh` | Hachage/lecture/écriture par blocs | `-euo` | Trois implémentations du même hachage par blocs (shell téléphone, Python hôte ×2). |
| `watch-build.sh` / `watch-progress.sh` | Suivi live de b1l-build | aucun / `-uo` | Doublon fonctionnel (même fichier de statut). |
| `watch-flash.sh`, `watch-system-flash.sh` | Suivi des flashs | aucun | Recouvrement. |
| `dashboard.sh` | Tableau de bord (zsh) | aucun | Chemins macOS-root en dur. |
| `ipsw-progress.sh`, `m5-progress.sh`, `m6-diff-progress.sh`, `m6-pull-progress.sh` | Barres de progression ponctuelles | aucun | Tailles et chemins en dur (`ipsw-progress.sh:3` = `/Users/mathis/…`) ; scripts jetables à remplacer par un seul `progress FILE TOTAL`. |
| `port-watch.sh` | Présence du port USB | aucun | OK. |
| `b2l-usb.py` | Console USB complète (log, ps, shot, tap, push/pull, apps, uiperf…) | — | `--help` OK ; 5 copies `.before-*`. |
| `usb-log.py` | Capture du port USB | — | Doublon de `b2l-usb.py log`. |
| `install-b1l-00xx-*.sh`, `install-translated-cache.sh`, `set-*.sh`, `build-ios-root.sh`, `build-system-image.sh`, `copy-tree.py` | Préparation de la racine iOS (anciens builds) | `-euo` | Scripts d'étapes historiques nommés par build. |
| `macos/*` | Racine macOS / dualboot | mixte | `hfs.util.sh` sans `set`. |
| `dsc/*.py` | Analyse du cache dyld | — | `iosurfexp.py` a l'en-tête copié de `iomfbexp.py` (ligne 2 identique). |
| `diag-app/`, `test-app/` | Apps de diagnostic | `-e` | 5 `.before-*` dans diag-app. |
| `aea-key.py`, `dt-table.py`, `dts-nodes.py`, `fdt2json.py`, `tv3.py`, `logs/mkinfo.py` | Utilitaires ponctuels | — | `tv3.py` sans shebang. |

Dépendances externes non décrites dans le dépôt : `~/Developer/android/platform-tools/adb`, `~/Developer/tools/mamba/envs/s10` (clang/objcopy/python), `/Library/Developer/KDKs/KDK_26.5_25F71.kdk`, `~/Developer/s10-port/{ref-scion,mu-work-b1l-touch,deps,build-mesa,build-metal,build-gl,device-s10}`. Le dossier `~/Developer/s10-port/` contient en vrac ~700 journaux `flash-*.log`, des `*.bak`, `run-00xx.sh`.

### 7.3 Proposition de fusion (minimale)

1. **Un seul fichier de configuration** (ex. `tools/b2l.env`, versionné, surchargeable par l'environnement) : série adb, chemins adb/KDK/mamba/Mu, partitions (`sda14` 57671680, `sda25` 7340032000), racine du dépôt. Tous les scripts le sourcent ; plus de `RF8M41AJVRX` en dur.
2. **Nom de set unique** : `b1l-build.sh` génère déjà `b2l_build_epoch.h` ; générer de même `b2l_metal_set.h` (`#define B2L_METAL_SET "b2l-metal-vNNN"`, `B2L_METAL_BUNDLE "B2LMetalvNNN"`) consommé par `B2LMetalAccel.cpp`, `b2l_userspace_seed.h`, `b2l_exec_graphics_diag.h`, `B2LSurface.cpp`.
3. **Déplacer `b1l-tools/` dans le dépôt** (`tools/host/`), sans les `.before-*`, en fusionnant : `system-add-gl.sh`→option de `system-add-fast.sh` ; `hash_device` en une fonction partagée ; `watch-progress.sh`→`watch-build.sh` ; `usb-log.py`→`b2l-usb.py log --out` ; les 4 `*-progress.sh`→un `progress.sh FILE TOTAL`.
4. **Mesa reproductible** : versionner les modifications en patchs (`git format-patch` contre l'arbre de Scion épinglé), vérifier le commit de `REF` dans `build-mesa.sh`, scripter `build-host-pan`.
5. Ajouter un `usage()` commun (`-h/--help`) et `set -euo pipefail` aux scripts qui n'en ont pas (sauf `b1l-build.sh`, qui gère ses erreurs par étape).

---

## 8. Problèmes classés par gravité

### Critique
- **C1 – Modifications Mesa hors dépôt** : `B1L-0422` (RWA_CPU_FALLBACK), `B1L-0459` (BGR10A2→BGRA8, `build-mesa/mesa-25.0.7/src/compiler/air/air_metal.c:1001`) et `B1L-0463` (bits d'usage privés, `:1408-1415`) n'existent que dans l'arbre de build (avec leurs `.before-*`), ni dans `apply.py` du worktree ni dans celui de `beyond2lte-ios`. Le prochain `build-mesa.sh` les efface (`scripts/build-mesa.sh:28-31`).
- **C2 – Isolation GPU nulle** : AS0 unique + ouverture libre + import/mmap d'IOSurface par ID global + soumission de chaînes arbitraires (R1, R2, R12).
- **C3 – Deux sources de vérité pour le noyau** : `xnu-overlay/…/B2LMetalAccel.cpp` et `B2LSurface.cpp` diffèrent de `xnu/` (l'overlay n'a pas les ajouts macOS B1L-0418/0429) ; `b1l-build.sh:21` construit depuis `~/Developer/s10-port/beyond2lte-ios`, pas depuis ce worktree.

### Élevé
- **E1 – Set Metal codé en dur** à ≥ 9 endroits : `B2LMetalAccel.cpp:56,67`, `b2l_exec_graphics_diag.h:72,120`, `b2l_userspace_seed.h:168-182` (v169) ; résidu `b2l-metal-v88` dans `B2LSurface.cpp:574` ; défaut `v7` dans `build-metal-scion.sh:8` ; commentaire `B2LMetalV4` dans `b2l_metal_plugin.m:3`. Combiné au « jamais remplacer un fichier existant » du noyau.
- **E2 – Course/UAF** sur les tables de buffers (R6).
- **E3 – Verrou global tenu pendant des attentes GPU** (R7).
- **E4 – TOCTOU SUBMIT** + handles ignorés (R3).
- **E5 – Interfaces mortes mais exposées** : 0x7f Show (R4), 0x7c SurfaceSeq (R5).
- **E6 – Surface scan-out libérée sous le DECON** (R9).
- **E7 – Patchs binaires de QuartzCore à adresses fixes 23G90** : `hakiosmetal_air.m:9683-9715`, `b2l_accel_gles.c:43-52`, `b2l_metal_test.m:30-40` (sûrs grâce à la comparaison du mot, mais cassent à chaque mise à jour d'iOS).
- **E8 – Dépendances externes non épinglées** (ref-scion, env mamba, KDK, Mu) et 28 600 lignes du traducteur AIR hors dépôt.

### Moyen
- **M1 – Double mise en route du Mali** : `B2LCPU.cpp:728-787` (reset, cœurs, job `b2l_gpu_job=1` par défaut, extinction) puis `hakios_mali_init()` (`:873`) refait tout (`b2l_mali_core.c` étapes 1-9).
- **M2 – Gouverneur DVFS mort et rapport faux** : `mali_pll=0` (`b2l_mali_core.c:269`), `mali_acpm=0` (`:297`), stubs ACPM (`:194-197`), `cmu_g3d=0` (`:1102`) → `pll_mhz()` renvoie 26 (`:1861-1869`), affiché par `B2LBattery.h:475` ; ~300 lignes PLL/rail/`g3d_off` inatteignables.
- **M3 – Sysctls ouverts et hors sujet** (R11) : `pac_watch` (arm64e) et `bind_cpu` vivent dans le pilote GPU.
- **M4 – Diagnostic lourd permanent** : `mali_freed[16384]` + `mali_recent[4096]` (~1 Mo statique), balayés à chaque libération (P7) ; `B2L_PARTIAL_VIEWS 1` « pour le diagnostic de B1L-0126 seulement » (`hakiosmetal_air.m:699`).
- **M5 – Un job à la fois / double flush L2** (P2, P3).
- **M6 – 242 fichiers `.before-*` versionnés** ; 54 copies de `hakiosmetal_air.m`, 27 de `apply.py` (~25 Mo), 36 dans `xnu-overlay/iokit/Kernel/arm` (dont `B2LFramebuffer.cpp.0312-async`, `B2LMaliService.cpp.0309-diag`) ; 110 de plus dans `xnu/`.
- **M7 – `apply.py` : 4410 lignes de remplacements de texte** sur Mesa (échoue proprement si le texte change — 119 `sys.exit`/`assert` — mais illisible et non rejouable en sens inverse).
- **M8 – Commentaires trompeurs** : en-têtes HakiOS « Galaxy S9 », « not yet run on the phone » (`B2LMaliService.cpp:40`, `b2l_mali_core.c:162-165`), « HakiosGPU/Adreno/freedreno » (`hakiosmetal_air.m:22-45`, `hakiosdrawable.m:40-50`), « not here: heaps, blit encoders, events » (`hakiosmetal_air.m:82-83`, faux aujourd'hui), « tzinit » vs `/weatherd` (`b2l_exec_graphics_diag.h:71, 95-98`), `MALI_G72` pour le G76 (`b2l_mali_core.c:278`).
- **M9 – Outillage** : doublons (§7.2), absence de `--help`, valeurs d'appareil en dur, scripts `set` manquant (`watch-*.sh`, `dashboard.sh`, `*-progress.sh`).
- **M10 – Tests absents** pour l'ABI `HakiosMaliUserClient`, `hakios.mali_va.h`, tables de pages ; test cassé `tests/test-ram-ranges.py:101`.
- **M11 – Le test Metal tourne à chaque boot** dans weatherd (`b2l_metal_test` = 1 par défaut, `b2l_exec_graphics_diag.h:82-100`).
- **M12 – Tas tiler non extensible** (R10) ; **fuite volontaire** des buffers « gardés » (R8).

### Faible
- vsync logiciel qui dérive (P11) ; troncature `bytesPerElement` (R13) ; taille de plan 32 bits (R14) ; parsing `strstr` de `kern.bootargs` à chaque création de device (`b2l_metal_plugin.m:83-93`, `b2l_gpu_icons=10` matche) ; `build-gl-app.sh` dépend de la sortie v9 de `build-gl.sh` ; GLES pour apps limité à une app codée en dur.

---

## 9. Questions ouvertes

1. **Fréquence GPU réelle** : `B2LCPU.cpp:618` prend le niveau ACPM strictement < 650 001 kHz de la table fvmap ; `metal-progress.md` dit « environ 676 MHz », ui-perf « 650 MHz ». Quel niveau est réellement choisi (ligne `B2L GPU DVFS: request … kHz` d'un journal récent) ?
2. **Isolation voulue ?** L'absence de contrôle d'accès (C2) est-elle un choix assumé pour un port de démonstration, ou faut-il viser un AS par processus (le G76 a 8 AS ; `AS_PRESENT` est journalisé par `B2LCPU.cpp:779-782`) ?
3. **IOSurface par ID** : le comportement d'iOS 26 réel pour `IOSurfaceLookup` d'une surface non globale n'a pas été vérifié ici ; R12 dépend de la réponse.
4. **0x7c / 0x7f** : un binaire sur le téléphone (outils Scion, anciens tests) utilise-t-il encore ces sélecteurs ? Rien dans le dépôt ni dans `ref-scion/tools/mesa`.
5. **IRQ job** : `kern.hakios.mali_irq` vaut 0 au boot (`b2l_mali_core.c:1356`) ; est-il mis à 1/2 par un script ou une app en usage normal ?
6. **JS2** : jamais utilisé ; le G76 l'expose-t-il ici (`JS_PRESENT` journalisé par `B2LCPU.cpp:741`) et servirait-il à séparer compute et vertex/tiler ?
7. **Deux Mesa dans un même processus** : libOSMesa (GL) et libhakiosair (Metal) embarquent chacune `hakios.drm.c` (états statiques séparés) ; un processus chargeant les deux ouvrirait deux connexions et deux tables de BO. Cas réel ou théorique ?
8. **Arbre Mesa** : y a-t-il d'autres modifications manuelles non taguées `B1L-` dans `build-mesa/mesa-25.0.7/src` (hors `compiler/air` et `hakios-drm`) ? Seuls les tags ont été comparés ; un `diff` contre une application fraîche d'`apply.py` (dans un dossier temporaire) le dirait.
9. **Overlay vs `xnu/`** : quels autres fichiers non GPU divergent (357 fichiers modifiés dans `xnu/`) ? Seuls les fichiers GPU ont été comparés.
10. **`b2l_gpu_job` au boot** : le job d'essai de `B2LCPU.cpp` est-il encore utile maintenant que `b2l_mali_core.c` fait les étapes 7-8 ?
11. **Repli CPU après 3 démarrages** : la remise à `B2LMetalV3` (`B2LMetalAccel.cpp:70-79`) n'est jamais annulée dans le boot ; voulu ?

---

*Non vérifié ici : exécution réelle sur le téléphone, contenu détaillé des 28 600 lignes du traducteur AIR de Scion, chemins panfrost modifiés par `apply.py` au-delà de leur liste, scripts `macos/` en profondeur.*
