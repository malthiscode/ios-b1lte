# Accélération GPU de macOS 27 sur le Galaxy S10 : plan

Écrit le 2026-11-29, après B1L-0420. Source principale : ios-guacamole, branche `macos27` (OnePlus 7 Pro, Adreno 640), `NOTES.md`
(sections « macOS 27 GPU first pass », « second pass », « regression gate », 2026-11-20 à 22) et les patches `xnu/macos27/0007`, `0009`,
`0010`. Notre pilote iOS est décrit dans `acceleration-gpu.md` et suivi dans `metal-progress.md`.

## 1. Comment guacamole a fait

### Côté noyau

| Patch | Ce qu'il fait | Pourquoi |
|---|---|---|
| 0007 | Le service de surfaces s'appelle `IOSurfaceRoot` sous macOS (`IOCoreSurfaceRoot` sous iOS) | IOSurface.framework de macOS cherche ce nom en boucle. Sinon WindowServer reste bloqué dans `-[CAWindowServer _detectDisplays]` |
| 0009 | Sous macOS, `IOAcceleratorES` hérite d'une classe `IOAccelerator` | `+[IOGPUMetalDevice registerAcceleratorService:]` cherche `IOServiceMatching("IOAccelerator")`. Sinon : « No suitable Metal devices present after 30 seconds », puis `abort()` toutes les 30 s |
| 0010 | La copie GPU vers l'écran accepte aussi le format `'&BGA'` (0x26424741) | WindowServer donne ses images en `'&BGA'`, le nom de CoreVideo pour du BGRA compressé. Comme ni l'IOSurface ni le plug-in ne compressent, c'est du BGRA linéaire |
| (pilote) | L'ouverture de type 5 (IOGPUDeviceUserClient d'Apple) reste refusée. Le plug-in ouvre l'accélérateur avec son propre type (`0x4147`) | IOGPU.framework d'Apple n'est pas émulé. Seul le plug-in parle au noyau |
| 0017 | `sweet_fb_bpr` : on lit le pas de ligne du plan 0 (5888) au lieu de celui de la surface (5760) | Sans ça, l'image du bureau apparaît cisaillée en bandes |

Les propriétés `MetalPluginName` et `MetalPluginClassName` de l'accélérateur désignent le plug-in à charger.

### Côté espace utilisateur

```
WindowServer / QuartzCore / apps (Metal d'Apple)
   ▼
NativeAdrenoMetal.bundle (/System/Library/Extensions)   — classe NativeAdrenoMetalDevice : IOGPUMetalDevice
   │   (UniXNU, IOGPUMetalDeviceShim.h ; -acceleratorPort rend le port du service)
   ▼
pont Metal → Vulkan (userland/metal2/bridge, Rust)
   ▼
libvulkan_freedreno.dylib (Turnip, Mesa compilé pour Darwin : build-turnip-darwin.py --target macos27)
   ▼
noyau : SweetAccelerator (ouverture 0x4147) → Adreno 640
```

- **Compilation** : `build-turnip-darwin.py --target macos27`, puis `build-adreno-metal-plugin.py --target macos27 --no-replay`. Les deux
  binaires arm64e sont « abaissés » (PAC retiré, `lower-macho.py`) puis re-signés ad hoc (`codesign --verify --strict` doit passer).
- **Installation** sur la racine macOS : le bundle et un fichier vide `.publish`, à côté de
  `/System/Library/Extensions/NativeAdrenoMetal.primelist`, la liste des 434 `.metallib` à précompiler (QuartzCore et SkyLight en tête).
- **Cache des shaders** : `/private/var/tmp/NativeAdrenoMetal.cache`, appartenant à `_windowserver` (uid 88), mode 0755, créé avant
  le lancement de WindowServer. Une copie en lecture seule est exposée dans `/Library/GPUBundles/NativeAdrenoMetal.cache` pour les autres
  processus.
- **Archives binaires** : au départ, tous les pipelines de CoreAnimation échouaient avec « BinaryArchiveMiss … compiler untried ».
  La correction : pour WindowServer seulement, et seulement pour les archives créées par QuartzCore, le pilote retire
  `MTLPipelineOptionFailOnBinaryArchiveMiss`, ce qui force la compilation au lancement.
- **Garde-fou** : un nouveau plug-in n'est accepté que si `LoginwindowUIShown` est atteint, sans plantage de WindowServer, et sans
  aucun refus du pilote pendant les 120 s qui suivent (`tools/check-macos27-plugin-gate.py`).

### Ordre dans lequel ça a marché chez eux

1. 0007 + 0008 : WindowServer s'initialise (écran, modes, tactile), puis s'arrête au bout de 30 s parce qu'il n'y a pas de Metal.
2. 0009 + plug-in : « Metal compositor activated », WindowServer reste vivant et envoie des images (swaps). L'écran montre du
   bruit, puis du noir (pipelines manquants).
3. Cache des shaders + retrait du FailOnBinaryArchiveMiss + 0010 : les images arrivent à l'écran, mais noires, car loginwindow
   n'était pas lancé.
4. loginwindow relancé à la main, bluetoothd coupé (Language Chooser bloqué sur `IOBluetoothHostController`) : écran blanc du
   choix de la langue, à environ 30 i/s.

Point important (`IOGPUMetalDeviceShim.h`) : SkyLight compose **en logiciel** (CompositorSW) quand l'appareil Metal n'a pas de port
d'accélérateur, et avec Metal quand il en a un. Sans pilote, il doit donc encore pouvoir afficher. Mais chez guacamole, l'absence totale
d'appareil Metal faisait `abort()` WindowServer au bout de 30 s.

## 2. Où on en est (B1L-0420)

| Élément | iOS | macOS |
|---|---|---|
| Noyau : `IOAcceleratorES` (HakiosMali), `MetalPluginName B2LMetalv169` | OK | Publié. Base `IOAccelerator` ajoutée en 0418 |
| `IOSurfaceRoot` | — | OK (0418) |
| Plug-in Metal `B2LMetalv169` (libhakiosmetal + libhakiosair, Mesa panfrost) | OK, installé sur SYSTEM (iOS) | **absent** de la racine macOS, et compilé pour iOS |
| Copie vers l'écran en `'&BGA'` | — | à vérifier dans `B2LFramebuffer.cpp` (équivalent de 0010) |
| Pas de ligne du plan (`bpr`) | — | à vérifier (équivalent de `sweet_fb_bpr`) |
| Images envoyées par WindowServer | — | **aucune pour l'instant** : à régler d'abord, voir `build-b1l-0387.md` |

## 3. Plan

### G0 — d'abord une image sans GPU (prérequis)

- Obtenir un premier swap de WindowServer (travail en cours, 0419–0421).
- Vérifier si WindowServer attend un appareil Metal. Si oui, il faut publier un appareil sans port d'accélérateur pour forcer
  CompositorSW, ou passer directement à G1.
- Reprendre 0010 et `sweet_fb_bpr` dans `B2LFramebuffer.cpp`, afin que les images `'&BGA'` à pas de ligne élargi s'affichent
  correctement.

### G1 — le plug-in Metal compilé pour macOS

- Recompiler libhakiosmetal et libhakiosair pour macOS 27 (SDK macOS, arm64e, puis abaissement comme sous iOS).
- La classe principale doit hériter de `IOGPUMetalDevice` (comme NativeAdrenoMetalDevice), avec `-acceleratorPort` qui rend le port du
  service HakiosMali. S'inspirer de l'`IOGPUMetalDeviceShim.h` d'UniXNU.
- Garder l'ouverture propre au pilote (pas le type 5 d'Apple), comme guacamole.
- Changer de nom de set : `b2l-metal-vN` ET `B2LMetalvN` (voir la mémoire « changement de set Metal »).
- Retirer de la version macOS les points d'accroche propres à iOS (adresses QuartzCore d'iOS). Sous macOS : lignes « plates » et pas de
  compression du framebuffer.

### G2 — installation sur la racine macOS (écriture dans USERDATA, avec l'accord du propriétaire)

- Bundle dans `/System/Library/Extensions/B2LMetalvN.bundle`, avec les dylibs Mesa.
- Dossier de cache `/private/var/tmp/<pilote>.cache` (uid 88, 0755), créé par le noyau au démarrage ou par un job launchd.
- Liste des `.metallib` de macOS à précompiler (QuartzCore du cryptex, SkyLight, QuartzCore de la racine).
- Même méthode de copie que pour les 32 fichiers du cryptex : resynchroniser, copier, envoyer seulement les blocs de 16 Mio modifiés.

### G3 — faire passer CoreAnimation de macOS

- Retirer `FailOnBinaryArchiveMiss` pour WindowServer et les archives QuartzCore.
- Vérifier le traducteur AIR → NIR sur les shaders de SkyLight et QuartzCore de macOS (sous iOS, les `phi` de struct et de pointeurs
  sont encore refusés ; voir la mémoire « Shaders RenderBox »).
- Objectif : « Metal compositor activated », puis une image non noire.

### G4 — session et vitesse

- loginwindow et l'écran de choix de la langue. Couper bluetoothd tant que le Bluetooth macOS n'est pas fait.
- Mesurer les images par seconde (guacamole : environ 30 i/s sur l'écran blanc).
- Mettre en place un garde-fou comme celui de guacamole : zéro refus du pilote pendant 120 s après `LoginwindowUIShown`.

## 4. Risques et questions ouvertes

- Notre pile est différente : Mesa panfrost via un pilote Gallium direct (Scion/hakios), pas Turnip/Vulkan. Il faut porter les idées
  de guacamole, pas son code.
- La mémoire : 8 Go sur le S10, macOS 27 plus le GPU. Guacamole se posait la même question avec 8 Go et un pool GPU de 2 Go.
- WindowServer de macOS peut demander des familles GPU propres au Mac (`supportsFamily`). Notre pilote ne répond aujourd'hui que A1 et
  C1.
- Il faut la base `IOAccelerator` sans casser iOS : elle est derrière `XNU_TARGET_OS_OSX`, c'est déjà le cas depuis 0418.
