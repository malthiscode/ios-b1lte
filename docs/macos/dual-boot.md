# Double démarrage macOS 27 / iOS 26 sur le Galaxy S10 (étude, 2026-11-27)

Statut : **étude et plan seulement.** Rien n'a été flashé, aucune partition écrite, rien téléchargé.
Le plan attend l'accord du propriétaire (section 6).

## 1. Le port de référence : ios-guacamole, branche `macos27`

Dépôt : https://github.com/coreycusick/ios-guacamole/tree/macos27 (lu le 2026-11-27, dernier commit `29d1335`
« xnu 0044: clock traps answered at the exception vector »).

**Correction :** ce n'est pas un OnePlus 7T mais un **OnePlus 7 Pro** (« guacamole », Snapdragon 855, Adreno 640).
Le 7T Pro (« hotdogg ») est un autre dépôt, `ios-hotdogg`, qui ne démarre pas encore.

Ce qu'il fait marcher : **macOS 27.2 (26B123)** et **iOS 27.2 (24B119)** avec le **même arbre XNU 12377** et les mêmes
pilotes « Sweet* ». Le téléphone se présente toujours comme `iPhone15,2` ; l'identité Mac (`Mac17,5`) n'est pas faite.

### 1.1 Chaîne de démarrage (pas d'UEFI)

```
Qualcomm ABL (stock) ──► boot_b : « shim » (Image arm64 vue comme un noyau Linux, contient le menu)
                          │   ramdisk = 2 charges utiles SWEETXNU (iOS 27 puis macOS 27, alignées 4 Kio)
                          ├─► iOS 27  : XNU + ADT + boot-args ufsroot=ios27
                          ├─► macOS 27: XNU + ADT + boot-args ufsroot=macos
                          └─► Android : relancé par le shim depuis boot_a
```

- `shim/` (menu.c, loader.c, android.c, ufs.c, fdt.c, mmu.c, start.S) : chargeur nu, sans UEFI.
- **Noyau : compilé depuis les sources**, pas de kernelcache Apple. `tools/mkmacos27kernel.sh` : même arbre xnu-12377,
  `PLATFORM=MacOSX` (SDK macosx, `XNU_TARGET_OS_OSX`), `KERNEL_CONFIGS=DEVELOPMENT`, config
  `xnu/macos27/MASTER.arm64.sweet.MacOSX`. Le script **refuse un noyau arm64e** (pas de PAC sur Kryo 485).
- **Device tree : celui d'iOS**, extrait de la charge iOS et retouché (`product-name`, `product-description`,
  `product-soc-name` pour « À propos de ce Mac »). Outils `tools/adt*.py`, `mkadt.py`.
- Paquetage : `mkpayload.py` (noyau + ADT + ligne de commande), `mkmenuboot.py` (deux charges, refuse > 46 Mio),
  `mkguacboot.py` (image boot Android), le tout piloté par `tools/mkmacos27boot.sh`.

### 1.2 D'où vient macOS

- IPSW **UniversalMac `Mac17,5` (MacBook Neo), 26B123** ; jamais dans git (`research/macos27/`).
- `tools/mkmacos27root-mac.sh` : extrait la racine système, les cryptex OS et App (→ `/System/Volumes/Preboot/Cryptexes`),
  les variantes « lowered » (PAC traduit) de la racine, des cryptex et des **caches dyld** (`dsc-system`, `dsc-driverkit`),
  puis fusionne le modèle Data (`System/Library/Templates/Data`) dans `/` avec `cp -n`.
- **Un seul volume HFS+ journalisé sensible à la casse** (`MacRoot27`, image creuse de 40 Go via `hdiutil`), converti en
  brut (`.cdr`) puis en sparse Android (`hfs2simg.py`) pour fastboot. **Pas d'APFS** (prévu plus tard).
  `/System/Volumes/Data` est un lien vers `/`.
- arm64e : toutes les instructions PAC de l'espace utilisateur sont réécrites en arm64 simple ; le noyau émule le reste
  (`docs/arm64e-lowering.md`). **C'est la même méthode que la nôtre** (`static-work`, `nc-static`).

### 1.3 Partitions (LUN0, secteurs de 4 Kio)

| Partition | Taille | Rôle |
|---|---|---|
| `userdata` | 64 Gio | Android |
| `ios27` | 81 Gio | racine iOS 27 ; anneau de journal noyau dans les 4 derniers Mio |
| `macos` | 81 Gio | racine macOS 27 (ancienne partition iOS 16) |
| (hors GPT) 4 Mio | — | premier bloc = dernier choix du menu (`SWBM`), seule écriture du shim |
| `boot_b` | — | image du menu ; `boot_a` reste Android |

Ils ont **repartitionné** (GPT réécrite, limite de 118 entrées d'ABL). **Pour nous c'est interdit** (règle GPT).

### 1.4 Choix de l'OS

Menu dessiné à partir d'images PNG : iOS 27 / macOS 27 / Android + Redémarrer / Éteindre. Volume ± pour bouger, Power
pour valider, toucher depuis `8e1173c`. Défaut = dernier choix, départ auto après 5 s. Chaque entrée a ses propres
boot-args ; seule la racine change (`ufsroot=ios27` / `ufsroot=macos`). L'entrée macOS est grisée si la charge manque.
Côté macOS ils retirent `-v`, `keepsyms`, `debug`, `serial`, `diag` (le mode verbeux gêne WindowServer).

### 1.5 Patchs propres à macOS

**Noyau** (`xnu/macos27/0001`–`0044`, sous `#if XNU_TARGET_OS_OSX`) ; les plus importants :

| Patch | Pourquoi |
|---|---|
| 0001 | syscall 435 (`pid_hibernate`) → `nosys` |
| 0002 | place en fin de physmap |
| 0003 / 0026 | E/S brutes UFS (copyout, UPL direct) |
| 0004 | nœud NVRAM `options` |
| 0005 / 0027 | politique Quarantine factice, responsabilité TCC |
| 0006 / 0008 / 0016 | `IOHIDSystem` de remplacement, `HIDParameters`, identité clavier |
| 0007 / 0009 / 0010 | nom `IOSurfaceRoot`, base `IOAccelerator`, format BGRA du framebuffer |
| 0011 | greffes cryptexd à zéro |
| 0012 | émulation SIMD (SHA3, SHA512, FHM, FRINTTS) que macOS utilise et que le CPU n'a pas |
| 0013 | console écran macOS : vraie taille du panneau, console muette |
| 0017 | **tactile → pointeur absolu** (doigt 0 = souris), paysage 1560×720 (`sweetfb_rot`, `sweetfb_div`), `IOMedia` « ufsroot0 » pour Disk Arbitration |
| 0018 / 0019 | trackpad, disk0, faux HCI Bluetooth |
| 0020–0024 | M2Scaler (copie de rectangles, tuiles HEIC), usecount IOSurface |
| 0025 | `F_NOCACHE` retombe sur une copie |
| 0029–0044 | GPU, batterie, profileur, journal, QoS, horloge rapide… (confort) |

**Espace utilisateur** (`tools/macos27-extras.sh`, `userland/macos/`) :
- launchd : `Boot.fips -N --tolerant` (le HMAC FIPS de corecrypto casse après traduction PAC) ;
  `sysstatuscheck` sans `RebootOnSuccess` ;
- `disabled.plist` : clocksyncd (bloquait WindowServer), bluetoothd, AppSSODaemon, fskitd ; sshd activé ;
- tâches ajoutées : Wi-Fi (`wland`), diagnostic, `sweet-displayd` (luminosité, Night Shift) ;
- `hfs.util` enveloppé (macOS 27 signale un HFS monté comme erreur d'E/S) ; `netsvc` (DHCP → configd) ;
  enveloppe de `logind` (marqueur de premier lancement, HFS ne vide pas `/var/run`) ;
- pilote Metal (Turnip) dans `/System/Library/Extensions` ;
- **cache dyld patché** : `patch-macos27-codesign-off.py` fait réussir les vérifications de signature de Security.framework
  (contournement large, assumé) ; `patch-macos27-ls-linkbinding.py` (LaunchServices).

**État chez eux :** bureau, Finder, Réglages, Safari, Metal, tactile en trackpad, clavier d'accessibilité, Wi-Fi,
luminosité. **Ne marche pas :** USB, Bluetooth, audio, trousseau, Mise à jour.

## 2. Ce qu'on a sur le S10

| | OnePlus 7 Pro | S10 (nous) |
|---|---|---|
| Premier étage | ABL Qualcomm | S-Boot Samsung (`G973FXXUHHXJ1`) |
| Chargeur | shim nu dans `boot_b` | Mu/Silicium UEFI dans BOOT (55 Mio) → `XnuLoader.efi` (lit le noyau dans son propre volume) |
| Menu | shim/menu.c | `XnuLoader` + `BootMenuDraw.c` (déjà : iOS / rester / recovery / redémarrer, `docs/boot-menu.md`) |
| Noyau | xnu-12377 source, non-arm64e | **xnu-12377 source aussi**, non-PAC, pilotes B2L |
| Device tree | ADT iOS retouché | ADT construit par le chargeur (`DeviceTree.c`, `boot-contract.md`) |
| Racine iOS | partition `ios27` | **USERDATA** (`rd=b2l-userdata`, HFS+), SYSTEM pour libs GPU et cache natif |
| PAC userland | traduit hors ligne | traduit hors ligne (`static-work`) + émulation noyau |
| Mémorisation du choix | 4 Kio hors GPT | variable UEFI en RAM (perdue au redémarrage) |

Conclusion : **l'architecture est presque la même.** Leur gros du travail macOS (patchs `0001`–`0017`, racine HFS,
launchd, dyld) se transpose ; le chargeur, lui, est déjà fait chez nous en UEFI.

## 3. Carte des partitions du S10 (SM-G973F, `sda`, relevé du 2026-11-03)

Source : `~/Developer/s10-port/device-s10/dump/byname.txt` et `partitions.txt` (tailles en Kio).

| Bloc | Nom | Taille | Statut |
|---|---|---|---|
| sda1 / sda2 / sda8 / sda24 | bota0–3 | 4,5 / 7,5 / 8 / 1,4 Mio | **INTERDIT** |
| sda3 | efs | 20 Mio | **INTERDIT** (IMEI) |
| sda4 / sda5 | param / up_param | 8 Mio | **INTERDIT** |
| sda6 | keystorage | 512 Kio | **INTERDIT** |
| sda7 | sec_efs | 20 Mio | **INTERDIT** |
| sda9 | steady | 4 Mio | ne pas toucher (sauvegardée) |
| sda10 / sda11 | uh / uhcfg | 2 / 4 Mio | **INTERDIT** |
| sda12 / sda13 | dtb / dtbo | 8 Mio | **INTERDIT** |
| sda14 | **boot** | 55 Mio | **UTILISÉ** : Mu UEFI + XnuLoader + noyau (flash libre) |
| sda15 | recovery | 64,5 Mio | **INTERDIT** (TWRP, notre filet) |
| sda16 | radio | 50 Mio | **INTERDIT** |
| sda17 | nad_refer | 1 Mio | ne pas toucher |
| sda18 | persistent | 512 Kio | ne pas toucher (sauvegardée) |
| sda19 | misc | 1 Mio | ne pas toucher (sauvegardée) |
| sda20 / sda21 | keyrefuge / keydata | 16 Mio | ne pas toucher |
| sda22 | dqmdbg | 16 Mio | ne pas toucher |
| sda23 | vbmeta | 64 Kio | **INTERDIT** |
| sda25 | **system** | 7,0 Gio | **UTILISÉ** : libs GPU, cache natif iOS (flash libre) |
| sda26 / sda27 | vendor / product | 1,5 Gio chacune | Android ; trop petites pour macOS |
| sda28 | odm | 4 Mio | Android |
| sda29 / sda31 | prism / cache | 600 Mio | Android ; trop petites |
| sda30 | optics | 30 Mio | Android |
| sda32 | omr | 50 Mio | ne pas toucher |
| sda33 | cp_debug | 5 Mio | ne pas toucher |
| sda34 | **userdata** | 465 Gio | **UTILISÉ** : racine iOS 26 HFS+ (image de 32 Gio) — demander avant écriture |
| sdd1 | cpefs | 6 Mio | **INTERDIT** |
| GPT (sda/sdb/sdc/sdd/sde) | — | — | **INTERDIT** : pas de repartitionnement |
| mmcblk0p1 | carte microSD | 29,8 Gio | présente au relevé ; pas de pilote SD dans XNU |

Seules BOOT, SYSTEM et USERDATA sont assez grandes et autorisées. macOS 27 demande **~25–40 Go** : il ne tient que
dans USERDATA.

## 4. Proposition pour le S10

### 4.1 Où placer macOS : une deuxième tranche de USERDATA (sans toucher la GPT)

L'image iOS fait 32 Gio et USERDATA 465 Gio : **~430 Gio sont libres après la fin du volume HFS iOS** `[VERIFY]` que
rien d'autre n'est écrit au-delà (lire l'en-tête HFS : `blockCount × blockSize`).

- Tranche macOS : par ex. **à 64 Gio du début de USERDATA, 64 Gio de long** (marge pour agrandir iOS).
- Le noyau ajoute une variante du sélecteur existant (`0005-b2l-userdata-root.patch`) :
  `rd=b2l-userdata@<décalage>` → vue HFS limitée à `[décalage, décalage+taille)`, validée par l'en-tête HFS à cet
  endroit, sans repli. La garde « seule la vue choisie peut écrire » reste ; iOS et macOS ne se voient pas en écriture.
- Anneau de journal : 4 Mio réservés à la fin de la tranche, comme eux.
- Plus tard Android : il lui faudrait son propre `userdata`… à rediscuter (voir 4.4).

Alternative écartée : vendor/product/prism/cache (trop petits), microSD (pas de pilote), nouvelle GPT (interdit).

### 4.2 Choix de l'OS : étendre le menu de XnuLoader

- BOOT (55 Mio) porte **deux noyaux** : `kernel.ios` (actuel) et `kernel.macos` (même arbre, `PLATFORM=MacOSX`).
  `[VERIFY]` la taille : leurs deux charges tiennent sous 46 Mio ; notre FV actuel doit être mesuré.
- Menu : **iOS 26 / macOS 27 / (Android, grisé) / rester / recovery / redémarrer**. Chaque entrée choisit le noyau et
  ses boot-args (`rd=b2l-userdata` ou `rd=b2l-userdata@…`), et retouche l'ADT (`product-name` etc. pour macOS).
- Mémoriser le choix : aujourd'hui en RAM. Pour survivre au redémarrage sans partition nouvelle, on peut l'écrire
  dans un bloc réservé de la tranche macOS — **mais c'est une écriture USERDATA depuis le chargeur** : proposé
  seulement plus tard, avec accord. En attendant, défaut = iOS (pas de risque de boucle).
- Le compte à rebours reste sur iOS ; macOS seulement sur choix explicite tant qu'il n'est pas stable.

### 4.3 Ce qu'on réutilise du noyau iOS

Tout le tronc B2L est commun : UFS natif et sélecteur de racine, HFS, console/journal USB (`b2l-usb.py`),
PlatformExpert, CPU/DVFS, batterie, luminosité, Wi-Fi BCM4375, émulation PAC. Compilation avec `XNU_TARGET_OS_OSX`
puis reprise des patchs guacamole en adaptant les noms Sweet → B2L :
- indispensables pour un bureau : 0001, 0002, 0004, 0005, 0006/0008/0016 (HID), 0007/0009/0010 (IOSurface, accel,
  framebuffer), 0011, 0012 (SIMD : `[VERIFY]` quelles extensions manquent sur l'Exynos 9820, M4 + A75/A55, ARMv8.2),
  0013 (console), 0017 (pointeur tactile + paysage), 0025/0026 (E/S) ;
- à voir après : M2Scaler, faux HCI Bluetooth, Disk Arbitration, Metal (notre pilote Mali, arrêté depuis 0353).

Espace utilisateur : reprendre leurs réglages launchd, `hfs.util`, `netsvc`, `logind`, et nos outils de traduction PAC
appliqués au cache dyld macOS. Le contournement de signature dans le cache dyld est à décider par le propriétaire
(c'est leur choix, pas forcément le nôtre ; on a AMFI de développement côté iOS).

### 4.4 Android plus tard

S-Boot ne lance que BOOT. Pour Android il faudrait que l'UEFI chaîne un noyau Linux (EFI stub) avec son ramdisk, et
une racine Android (vendor/product/system Samsung). SYSTEM est déjà pris par nous ; à replanifier quand on y sera.

## 5. Plan par étapes

| Étape | Contenu | Écrit sur le téléphone ? |
|---|---|---|
| M0 | Accord du propriétaire + **téléchargement de l'IPSW UniversalMac 26B123** (~18 Go) | non |
| M1 | Construire le noyau `PLATFORM=MacOSX` (même xnu, mêmes B2L) ; corriger jusqu'à ce qu'il compile | non |
| M2 | Patchs noyau macOS minimaux (0001–0005, 0011–0013) ; sélecteur `rd=b2l-userdata@` + tests ASan comme `test_ufs_disk.py` | non |
| M3 | Menu XnuLoader à deux noyaux ; tests `boot_menu_test.c` ; mesurer BOOT | **BOOT** (libre) — iOS reste le défaut |
| M4 | Racine macOS : extraction, traduction PAC du cache dyld, réglages launchd, image HFS 64 Gio | non |
| M5 | Lire l'en-tête HFS iOS, puis écrire la tranche macOS dans USERDATA | **USERDATA → demander** |
| M6 | Premier démarrage macOS en console (`-v`, journal USB) jusqu'à launchd | BOOT |
| M7 | Bureau : HID/pointeur tactile, framebuffer, WindowServer, login | BOOT |
| M8 | Wi-Fi, luminosité, batterie, puis APFS / Metal / identité Mac | BOOT |
| M9 | Android (chaînage Linux) | à replanifier |

## 6. Questions pour le propriétaire

1. D'accord pour télécharger l'IPSW macOS 27 (UniversalMac, plusieurs dizaines de Go) ?
2. D'accord pour la **tranche USERDATA** (macOS à 64 Gio du début, 64 Gio) plutôt que toute autre place ?
3. Contournement global de la signature dans le cache dyld macOS : oui comme guacamole, ou on cherche une voie AMFI ?

## 7. Avancement

### M0 — IPSW téléchargé (2026-11-27)

`~/Developer/s10-port/ipsw-macos-26B123/UniversalMac_27.2_26B123_Restore.ipsw` : 25 595 669 503 octets, SHA-256
`6613b34e8589db2202a01ec37a2648afb141ece13428175183f8f3e38438534f` vérifié (valeur d'ipsw.me). Pas encore extrait.
Suivi de téléchargement : `b1l-tools/ipsw-progress.sh`.

### M1 — noyau B2L en `PLATFORM=MacOSX` compilé (2026-11-27)

Commande (même arbre xnu que iOS, dossiers de build et de dépendances séparés) :

```bash
cd ~/Developer/s10-port/beyond2lte-ios && env KDKROOT=/Library/Developer/KDKs/KDK_26.5_25F71.kdk B2L_DEPSROOT=$HOME/Developer/s10-port/deps-macos BUILD_DIR=$PWD/out/xnu-macos bash scripts/build-kernel.sh CWARNFLAGS=-w CXXWARNFLAGS=-w PLATFORM=MacOSX PLATFORM_FOR_CONFIG=MacOSX
```

Résultat : `out/xnu-macos/obj/DEVELOPMENT_ARM64_B2L/kernel.development.b2l`, Mach-O arm64, `LC_BUILD_VERSION` plateforme 1
(macOS), 22 958 776 octets, SHA-256 `5b3d7607…c205c96aa`. Journal : `out/build-macos-m1.log`. **Jamais démarré.**

Changements (sauvegardes `.before-macos-m1`) :

| Fichier | Changement | Effet sur iOS |
|---|---|---|
| `xnu/config/MASTER.arm64.b2l.MacOSX` (nouveau) | `MASTER.arm64.MacOSX` + les mêmes écarts B2L que `MASTER.arm64.b2l` (`nos_arm_asm nos_arm_pmap`, pas de compteurs CPU, `CONFIG_VNODES=65536`, `options B2L`) | aucun (choisi seulement si plateforme MacOSX) |
| `xnu/osfmk/mach/arm/vm_param.h` | sur B2L, macOS garde l'espace utilisateur d'iOS (`0xFC0000000`, 63 Gio) : B2L est en pages de **4 Kio**, la commpage doit rester au-dessus (assertion de `pmap.c`) | aucun |
| `xnu/osfmk/arm/commpage/commpage_asm.s` | `.arch_extension lse` sur B2L (la commpage macOS utilise `casa` ; tous les cœurs 9820 sont ARMv8.2) | fichier propre à macOS |
| `xnu/bsd/b2l_hfs/b2l_hfs_encodings_osx.c` (nouveau) + `bsd/conf/files` | convertisseurs d'encodage HFS, compilés seulement si `XNU_TARGET_OS_OSX` ; compteur renommé `b2l_hfs_encodings_allocated` | fichier vide |
| `~/Developer/s10-port/deps-macos` (clone de `deps`) | `libfirehose_kernel.a` recompilé avec `-sdk macosx ARCHS=arm64 VALID_ARCHS=arm64` | `deps` d'iOS intact |

Points ouverts :
- **Pages de 4 Kio** : macOS arm64 n'a jamais tourné en 4 Kio chez Apple. Les binaires sont alignés 16 Kio (ça marche
  pour iOS ici), mais il faut vérifier dyld, la région partagée et Rosetta (absent). `[VERIFY]` au premier démarrage.
- **Espace utilisateur de 63 Gio** au lieu de 128 Tio : le cache dyld macOS doit tenir dedans `[VERIFY]` à l'extraction.
- **Version Darwin** : le noyau dit 25.5.0 (KDK 26.5) ; macOS 27 attend Darwin 26 `[VERIFY]` si des démons comparent.
- `scripts/build-firehose.sh` pointe vers `out/build-env-0063/env.sh`, qui n'existe plus ; j'ai utilisé `build-env-local`.
- Le noyau iOS n'a pas été recompilé après ces changements ; ils sont tous conditionnés à macOS, mais le prochain build
  iOS via `b1l-build.sh` le confirmera.

### M2 — patchs noyau macOS minimaux + tranche USERDATA (2026-11-27)

Patchs guacamole repris (idées réécrites pour B2L, source citée en commentaire ; leur licence est `NOASSERTION`, donc
pas de copie brute). Sauvegardes `.before-macos-m2`.

| guacamole | Chez nous | Fichier |
|---|---|---|
| 0001 `pid_hibernate` | **inutile** : notre `syscalls.master` donne déjà `nosys` hors iOS | — |
| 0002 place physmap | **repris** sous `ARM64_BOARD_CONFIG_B2L` (macOS active `ARM_LARGE_MEMORY`, B2L n'a pas de PPL) | `osfmk/arm64/arm_vm_init.c` |
| 0003 E/S brutes UFS | **inutile** : nos `b2l_read`/`b2l_write` copient par `uiomove` hors verrou, pas de `physio`/`B_PHYS` | — |
| 0004 NVRAM `/options` | **repris**, macOS seul : banque CHRP vide de 64 Kio en RAM, nœud `/options`, `publishNVRAM()` | `iokit/Kernel/arm/B2LPlatformExpert.cpp` |
| 0005 politique Quarantine | **reprise**, macOS seul, enregistrée après Sandbox | `bsd/kern/b2l_sandbox.c` |
| 0011 greffes cryptex | **repris**, macOS seul, à côté du bloc purgeable B1L-0254 | `bsd/vfs/vfs_syscalls.c` |
| 0013 console/écran | **inutile pour l'instant** : notre framebuffer donne déjà la taille du panneau ; console muette → M7 | — |

**Tranche USERDATA** (tous les noyaux, même code) :
- `b2l_ufs_root_slice()` dans `bsd/dev/b2l_ufs_aux.c` (xnu et xnu-overlay identiques).
- Options de démarrage, seulement avec `rd=b2l-userdata` : `b2l_root_off_gib=<N> b2l_root_gib=<M>`.
  0/0 = toute la partition (comportement iOS actuel). Une seule des deux, un dépassement ou un mauvais alignement →
  **pas de racine du tout**, aucune lecture, jamais de repli. Le nœud `b2lufs0pN` de USERDATA devient la tranche,
  et l'étendue en écriture est limitée à la tranche.
- Exemple macOS prévu : `rd=b2l-userdata b2l_root_off_gib=64 b2l_root_gib=64`. **Ne pas activer `b2l_native_cache`**
  sous macOS (c'est le cache iOS sur SYSTEM).
- Tests (ASan/UBSan) : `tests/test-ufs-aux.c` (bornes, débordements, nuls) et `tests/test_ufs_disk.py xnu --overlay`
  (refus sans lecture, 0/0 inchangé, tranche ignorée pour SYSTEM). Les deux passent.

Builds :
- macOS : `out/xnu-macos/obj/DEVELOPMENT_ARM64_B2L/kernel.development.b2l`, plateforme 1, SHA-256 `3475e1b676f4d83a…`,
  journal `out/build-macos-m2.log`.
- iOS (vérification seule, dossier `out/xnu-ios-check`, pas `xnu-b2l-ref`) : `mach.development.b2l`, plateforme 2,
  sans Quarantine, avec la tranche. Journal `out/build-ios-check-m2.log`. Pas de numéro B1L, rien flashé.

À noter pour M3 : en macOS le noyau est lié à `0xfffffe0007004000` (iOS : `0xfffffff007004000`). XnuLoader doit
l'accepter `[VERIFY]` (`virtBase`, `boot-contract.md`).

### M3 — menu à deux noyaux dans BOOT (B1L-0386, 2026-11-27)

Détails : `docs/journal/build-b1l-0386.md`. Menu iOS / **macOS** / rester / recovery / redémarrer. Le second noyau est un
second bloc `B2LXNU02` dans BOOT (49,99 Mo utilisés sur 55 Mio). iOS reste le choix automatique. Flashé, BOOT-OK.
macOS ne peut pas encore démarrer jusqu'au bout : sa tranche USERDATA n'existe pas (M5, accord du propriétaire requis).

### M4 — racine macOS 27 sur l'hôte (2026-11-27, **image pas encore remplie : sudo à lancer**)

Dossier : `~/Developer/s10-port/macos-root-26B123/` (l'IPSW reste dans `ipsw-macos-26B123/`). Rien n'est écrit sur le téléphone.

**Extraction.** Manifeste, identité « Customer Erase Install », 59 modèles (`j*ap`, `vma2macosap`) ; le cryptex
`141-12322-172` (seul `j873gap`) est écarté. Déchiffrés avec `b1l-tools/aea-key.py` + `aea decrypt` :

| Image | Fichier IPSW | SHA-256 déchiffré |
|---|---|---|
| `ipsw/OS.dmg` (racine système, 14,3 Go) | `141-12228-170.dmg.aea` | `fbfcbd814642413fa2a919d8b35bfec9bddc8e5f0281c7385b3b4e633099ce4d` |
| `ipsw/SystemOS.dmg` (cryptex OS, caches dyld) | `141-12293-172.dmg.aea` | `b1474145f881619882a27bc315f1246e6a35cc14727fb2fc3c40cfa89df60cc7` |
| `ipsw/AppOS.dmg` (cryptex App) | `141-12233-175.dmg` | `324a7b376b2b009d756e46bcddbc7d2b5997ece512835b601a654b70fc26545b` |

Dans la racine Apple, `System/Cryptexes/{OS,App}` sont déjà des liens vers `System/Volumes/Preboot/Cryptexes/{OS,App}` :
on copie les cryptex là.

**Traduction PAC du cache dyld** (`nc-static apply`, le même outil que `out-0250`) : `dsc-system-orig` → `dsc-system-lowered`
(79 fichiers, 6,5 Go). Journal `apply-system.txt` :
- **46 025 087 mots traduits** (iOS : 41 502 070) ; 4 115 images ; 563 597 îlots `braa` réécrits ; corecrypto exclu (5 468) ;
- `compare` fichier par fichier : 79/79, **0 changement inattendu** (`compare-system.txt`) ;
- `scan` après coup : 200 mots restants (iOS `out-0250` : 162, même comportement de l'outil).
- **Cache DriverKit non traduit** : `nc-static` refuse (« main cache unreadable », il exige une image corecrypto unique).
  Sans effet tant qu'aucun dext ne tourne.

**Taille du cache vs noyau B2L macOS.** Cache : `sharedRegionStart 0x180000000`, `sharedRegionSize 0x1cbb28000` (7,18 Gio),
`maxSlide 0x20000000` → fin max `0x36bb28000` (13,7 Gio) : **tient largement sous `0xFC0000000`** (63 Gio).
**Mais blocage pour M6 :** `xnu/osfmk/mach/shared_region.h` fixe `SHARED_REGION_SIZE_ARM64 0x180000000` (6 Gio) pour toutes
les plateformes, plus petit que le cache macOS (7,18 Gio) : dyld refusera de le mapper. Il faut une taille macOS sur B2L
(par ex. `0x200000000` sous `XNU_TARGET_OS_OSX`, 8 Gio ; la marge de glissement se réduit alors à ~0,8 Gio) `[VERIFY]` contre
`vm_shared_region.c` et dyld. Non modifié en M4 (c'est du noyau).

**Programmes hors cache** (scan en lecture utilisateur, quelques fichiers illisibles) : ~15,65 M mots dans la racine, 185 579
dans le cryptex OS, 21 327 dans le cryptex App. Traduits sur place par l'étape 7 du script.

**Réglages launchd** : `b1l-tools/macos/prepare-macos-root.py` (auto-test `--self-test`). Sous macOS 27, les tâches `Boot`
sont du XML **embarqué dans `/sbin/launchd`** (deux copies) ; on renomme des clés à longueur égale, dans le seul dict de la tâche :
`Boot.fips` `RequireSuccess` → `B2LTolerantFip`, `Boot.sysstatuscheck` `RebootOnSuccess` → `B2LNoRebootOnSu` (4 renommages,
54 octets, testé sur une copie). `disabled.plist` : `com.apple.clocksyncd`, `com.apple.bluetoothd`, `com.apple.AppSSODaemon`,
`com.apple.filesystems.fskitd` (libellés lus dans les plists). `System/Volumes/Data` → lien `../..`. Le modèle Data est fusionné
par `cp -Rpn` (fichiers existants gardés).

**Image** : `b1l-tools/macos/build-macos-root.sh` (**sudo**, pour garder les propriétaires numériques, comme `build-ios-root.sh`).
HFSX journalisé `B2LMACROOT`, 64 Gio virtuels en **`.sparseimage`** : un `.cdr` brut de 64 Gio occupe vraiment 64 Go ici
(essayé puis supprimé, le disque tombait à 16 Go libres). Le hash noté est celui du volume brut (`/dev/rdiskN`), c.-à-d.
ce qui sera écrit en M5 à 64 Gio de USERDATA (`rd=b2l-userdata b2l_root_off_gib=64 b2l_root_gib=64`).
Étapes : copie racine + cryptex, modèle Data, launchd, remplacement en place des 79 fichiers de cache (vérifiés contre
l'original), `macho-apply`, `fsck_hfs -fn`, SHA-256 → `macos27-root.raw.sha256`.

**Contournement de signature dans le cache dyld : décision du propriétaire (2026-11-27) = revue le même soir : **option (a), comme guacamole**, limitée aux mêmes fonctions et vérifiée octet par octet (confiée à la session M4).** guacamole fait réussir
les vérifications de Security.framework dans le cache (contournement large). Chez nous, rien n'est encore fait ; options :
(a) même chose, appliquée avec `nc-static nop-call`-like sur des adresses vérifiées du cache traduit ; (b) ne rien patcher et
voir au premier démarrage (M6) ce qui échoue vraiment (le noyau B2L ne fait pas respecter les signatures, comme pour iOS).

À faire : lancer le script en sudo, puis noter ici l'empreinte et `fsck_hfs`.

**Région partagée (point soulevé par M4), décision du 2026-11-27 : ne pas changer pour l'instant.** guacamole démarre
macOS 27 avec le même xnu-12377 public (`SHARED_REGION_SIZE_ARM64 = 0x180000000`, 6 Gio) et aucun de ses 44 patchs n'y
touche. La taille de l'en-tête du cache (7,18 Gio) n'est donc pas forcément ce que dyld place. `[VERIFY]` en M6 : si dyld
refuse le cache (« shared region » / `shared_region_map_and_slide` en erreur dans le journal USB), passer à `0x200000000`
sous `XNU_TARGET_OS_OSX && ARM64_BOARD_CONFIG_B2L` dans `osfmk/mach/shared_region.h`.

#### M4 bis — contournement de signature du cache dyld (option a retenue, 2026-11-27)

Le propriétaire a tranché la question 3 (« ok on fait ça ») : on applique le contournement, comme guacamole option (a).
Nécessaire parce qu'on a réécrit les octets de code de tous les Mach-O (lowering PAC) : leurs cdhash ne correspondent
plus à leur CodeDirectory, et l'OS les rejetterait.

**Outil** : `b1l-tools/macos/patch-macos27-codesign-off.py` (réécrit de zéro, idée seule reprise de guacamole dont la
licence est NOASSERTION ; auto-test `--self-test`). Il résout les adresses par `nm` sur le binaire Security extrait (pas
d'adresses en dur), repère le sous-fichier+décalage via les mappings du cache, écrit sur place, et compare ensuite octet
par octet contre le cache non patché. Fonctions neutralisées dans le cache **déjà traduit PAC** :

| Fonction | Patch |
|---|---|
| `_SecCodeCheckValidity`, `_SecStaticCodeCheckValidity`, `_SecRequirementEvaluate`, `_SecCodeValidateFileResource` | `mov w0,#0 ; ret` (OSStatus `errSecSuccess`) |
| `_SecTaskValidateForRequirement` | `mov w0,#1 ; ret` (Boolean vrai) |
| `SecStaticCode::validateDirectory`, `::validateNonResourceComponents`, `::staticValidate` | `ret` (void ; ces méthodes lèvent une exception en cas d'échec, un retour immédiat vaut succès) |

Les prologues `pacibsp` sont déjà des NOP (faits par le lowering), donc `ret` seul rend la main correctement (x30 = adresse
de retour simple posée par `bl`). La validation des hachages de page de l'exécutable (`CodeDirectory::validateExecutableSlots`,
celle que notre réécriture casse) n'est atteinte qu'à travers `staticValidate` : couverte indirectement, pas patchée en direct.

**Reproductible** : `b1l-tools/macos/prep-codesign-off.sh` (sans sudo) extrait Security du cache intact de `SystemOS.dmg`
(le cache traduit échoue au contrôle de signature de l'extracteur ; seuls les octets de code diffèrent, pas la disposition,
donc les adresses sont identiques), clone `dsc-system-lowered` → `dsc-system-signoff` (clonefile APFS) et applique l'outil.
Résultat vérifié : **8 fonctions patchées**, un seul sous-fichier touché (`.01`), **47 octets changés, 0 inattendu** par rapport
au cache traduit. `build-macos-root.sh` lit désormais `dsc-system-signoff` (étape 6) : un build neuf est donc autonome.

**Dans l'image déjà construite** : `b1l-tools/macos/apply-codesign-off-to-image.sh` (**sudo**) remplace sur place les
sous-fichiers de cache qui diffèrent entre `dsc-system-lowered` et `dsc-system-signoff` (seul `.01`), vérifie, relance
`fsck_hfs -fn` et réécrit `macos27-root.raw.sha256` (suffixe « codesign-off »). À lancer après la fin de `build-macos-root.sh`.

**Risque résiduel (à vérifier au boot M6)** : court-circuiter `staticValidate` laisse l'état C++ `mValidated` non positionné ;
si un appelant interne direct rejette encore, étendre la liste. Le noyau B2L ne fait de toute façon pas respecter les
signatures (comme pour iOS), donc ce patch ne concerne que la validation faite en espace utilisateur par Security.framework.

#### M4 — image construite et vérifiée (2026-11-27)

`build-macos-root.sh` lancé en sudo (racine root:wheel), puis `apply-codesign-off-to-image.sh` pour injecter le cache signé
dans l'image déjà construite. Cache traduit : 79 fichiers ; hors-cache : `macho-apply` OK (il reste 4 mots dans un binaire,
comme le résidu iOS). `fsck_hfs -fn` : « The volume B2LMACROOT appears to be OK ».

- **Image** : `~/Developer/s10-port/macos-root-26B123/macos27-root.sparseimage` — HFSX journalisé `B2LMACROOT`, 64 Gio virtuels,
  ~30 Go réels.
- **SHA-256 du volume brut de 64 Gio (avec contournement de signature)** :
  `8a81cd2cba2768afeed3f363b5ab359c07568400bc11ddeff4aff48d9c8f1d9b` (`macos27-root.raw.sha256`). C'est ce qui sera écrit en
  M5 à 64 Gio du début de USERDATA (`rd=b2l-userdata b2l_root_off_gib=64 b2l_root_gib=64`).
- Hash refait avec `openssl dgst -sha256` (fasthash-image.sh, ~3-4× plus vite que le `shasum` Perl) ; `build-macos-root.sh` et
  `apply-codesign-off-to-image.sh` utilisent désormais openssl aussi.

**M4 terminé.** Rien écrit sur le téléphone. Reste côté noyau avant M6 : la taille de région partagée (voir plus haut).

#### M4 — région partagée agrandie pour macOS (2026-11-27, résout le blocage noté plus haut)

`xnu/osfmk/vm/vm_shared_region.c` (sauvegarde `.before-macos-m4`), dans le `case CPU_TYPE_ARM64` de
`vm_shared_region_create()`, sous `#if XNU_TARGET_OS_OSX` seulement : `size` et `pmap_nesting_size` passent de
`SHARED_REGION_SIZE_ARM64` (6 Gio) à **8 Gio (`0x200000000`)**. La base reste `0x180000000`, donc fin `0x380000000`,
bien sous la limite utilisateur de 63 Gio (`0xFC0000000`) ; il reste ~0,8 Gio de marge de glissement (le cache en demande
0,5, `maxSlide 0x20000000`). iOS garde la macro (6 Gio), aucune frontière commpage/pmap ne bouge. La macro
`shared_region.h` n'est pas touchée.

Compilé : `out/xnu-macos/obj/DEVELOPMENT_ARM64_B2L/kernel.development.b2l`, 22 959 096 octets, SHA-256
`e57e8cdc4509ace3d9781f51bbbeac3598926281fff5839d3a3b5ee37f8e7b89`, journal `out/build-macos-m4-sharedregion.log`, 0 erreur.
**Jamais démarré.** iOS non recompilé (changement dans un bloc macOS seul ; un prochain build iOS via `b1l-build.sh`
le confirmera, comme en M1/M2).
