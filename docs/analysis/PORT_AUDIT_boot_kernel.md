# Audit du port : chaîne de démarrage, noyau, pilotes, outillage (hors GPU/Metal)

Phase 1 du refactor, lecture seule. Date : 2026-12-04. Branche `refactor/clean-architecture` (commit `f0458c7`).
Périmètre : tout sauf GPU/Metal/Mesa (`userspace/metal`, `userspace/mesa`, `B2LMali*`, `B2LMetalAccel`, `b2l_mali_core.c`,
`B2LSurface*` côté accélération), étudié par un autre agent.

Conventions :
- `xnu/` = l'arbre noyau réel (ignoré par Git), `ov/` = `xnu-overlay/`, `b1l-tools/` = `~/Developer/s10-port/b1l-tools/`
  (hors dépôt), `docs-ext/` = `~/Port iOS 26 to S10/docs/` (hors dépôt), `mu/` = `~/Developer/s10-port/mu-work-b1l-touch/`.
- Chaque affirmation cite `fichier:ligne`. Ce qui n'a pas pu être vérifié dans le code est en section 7.
- L'état « marche » vient des notes de build et de `docs/perf/BASELINE.md`, pas d'un essai sur le téléphone (interdit ici).

---

## 1. Arborescence et rôle des dossiers (hors GPU)

| Dossier | Rôle | Remarques |
|---|---|---|
| `uefi/XnuLoader/` | Application EFI qui lit le noyau dans la partition BOOT, construit le device tree Apple et `boot_args`, quitte l'UEFI et saute dans XNU. Menu de démarrage iOS/macOS. | 36 fichiers, dont 15 copies `.before-*`. `MenuIcons.h` = 1,4 Mo généré. |
| `uefi/BootSurvey/` | Application EFI de relevé en lecture seule (`BootSurvey.c:2`). | Construite par `B2LXnuPkg.dsc:35`, jamais embarquée (`prepare-boot-firmware.py` n'ajoute que le loader, `build-boot-firmware.sh:13-15`). |
| `uefi/B2LXnuPkg.dsc` | Paquet EDK II du loader. | Profil écran par défaut « S10+ » (`B2LXnuPkg.dsc:11-15`). |
| `common/cache/` | Cœur du cache natif partagé loader + noyau (`b2l_cache_core.c`, `CacheHfs.c`, `CacheSha.c`). | Copié dans le loader par `build-efi.sh:20` et dans `xnu/bsd/kern/` par `prepare-xnu.sh:83-89`. |
| `common/smp/` | En-têtes partagés loader + noyau : page de démarrage des CPU secondaires, topologie. | Copiés par `build-efi.sh:21` et `prepare-xnu.sh:92-98`. |
| `common/memory/` | Plages RAM autorisées (`b2l_ram_ranges.h`) et relevés DT des réserves mémoire. | `b2l_ram_ranges.h` en double dans `ov/pexpert/pexpert/arm64/`. Les deux JSON sont identiques (vérifié par `cmp`). |
| `xnu-overlay/` | Fichiers ajoutés ou remplacés dans xnu : pilotes (`iokit/Kernel/arm`, `bsd/dev`), émulation arm64e (`osfmk/arm64`), AMFI/sandbox/cache (`bsd/kern`), crypto (`libkern/crypto`), HFS (`bsd/b2l_hfs`), pthread, config `MASTER.arm64.b2l`. | 285 fichiers dont 119 copies. Contient aussi 7 fichiers Apple complets modifiés (voir 4.3). |
| `patches/` | 73 patches sur xnu `ac9718fb`. `0001..0059` appliqués par `prepare-xnu.sh:10-69` ; `0100..0113` jamais appliqués par un script. | 2 patches invalides (P-C2). |
| `scripts/` | Préparation xnu, build noyau/EFI/firmware, paquet `boot.img`, extraction de journaux, outils de cache natif, scripts GPU. | 52 scripts + 7 copies. `scripts/test-*.sh` doublonnent `tests/`. |
| `tests/` | Tests hôtes C et Python (loader, DT, arena, SMP, UFS, AMFI, sandbox, HID…). | 83 scripts ; 38 échouent (`docs/perf/BASELINE.md`). Pas de lanceur commun. |
| `tools/` | Outils divers (police, ISA, EAGL). | `scan-isa.py:17-18` a des chemins absolus de la machine. |
| `userspace/` (hors `metal`, `mesa`) | Dylib injectée dans SpringBoard (`b2l-springboard.m`), amorce d'apps système, outil BlueTool (`b2l-bluetool.c`), compat HFS, fond d'écran. | Payloads compilés puis embarqués dans le noyau sous forme de tableaux C (voir 2.6). |
| `docs/` | 198 notes : `build-0001..0100` (époque S10+), `build-b1l-0138` et `build-b1l-140..209` (S10), documents thématiques. | Rien après B1L-0209 dans le dépôt (voir P-H9). |
| Hors dépôt : `b1l-tools/` | Le vrai pipeline : `b1l-build.sh` (build + paquet + flash), `flash-*.sh`, `system-add-fast.sh`, `b2l-usb.py`, `dashboard.sh`, scripts macOS. | Non versionné (`docs/ai/STATUS.md`). |
| Hors dépôt : `mu/` | Arbre Project Mu (Mu-Silicium) qui produit `SILICIUM_UEFI.fd` avec le loader embarqué. | 34 modifications non commitées, dont le pilote tactile `B2LTouchDxe` (P-H2). |

---

## 2. Chaîne de démarrage

### 2.1 Diagramme

```mermaid
flowchart TD
  A[Mise sous tension<br/>Samsung S-Boot, partition BOOT sda14] -->|charge le « noyau » Android v1| B[BootShim<br/>Mu BootShim.S, FD_BASE 0xC9000000]
  B --> C[Mu UEFI SILICIUM_UEFI.fd 4 Mio<br/>mu-work-b1l-touch, DTB ajoutée à la fin]
  C -->|application EFI par défaut| D[XnuLoader.efi<br/>menu iOS / macOS, 5 s]
  D -->|B2lLoadBootPayload| E[Trailer B2LXNU02 dans BOOT<br/>graine 256 o + MAC Wi-Fi optionnelle + Mach-O]
  E --> F[Loader : arène RAM ≥1 Gio, RAM en plus,<br/>page des CPU secondaires, cache natif,<br/>device tree Apple, boot_args, ligne de commande codée]
  F -->|ExitBootServices + MMU off<br/>XnuHandoff.S| G[XNU start.s, B2L DEVELOPMENT ARM64]
  G --> H[Plateforme : GICv2, timer INTID 27,<br/>8 CPU PSCI, B2LPlatformExpert, B2LCPU]
  H --> I[Pilotes IOKit/BSD : UFS natif, HFS, framebuffer,<br/>tactile, HID, batterie, USB-ACM, Wi-Fi, BT, audio]
  I --> J{Choix du menu}
  J -->|iOS| K[Racine HFS dans USERDATA rd=b2l-userdata<br/>cache natif appliqué, fichiers publiés par le noyau]
  J -->|macOS| M[Tranche HFS de USERDATA à 64 Gio<br/>b2l_root_off_gib=64]
  K --> L[launchd → services → backboardd → SpringBoard<br/>+ dylibs injectées par le noyau]
  M --> N[launchd macOS → connexion automatique<br/>WindowServer plante]
```

### 2.2 Étapes, fichiers clés, état

| # | Étape | Fichiers | État (source) |
|---|---|---|---|
| 1 | S-Boot charge BOOT comme un noyau Android v1. Le « noyau » est `BootShim + FD + DTB`. | `scripts/package-boot.py:221-237` | Marche (builds flashés). |
| 2 | BootShim saute dans le FD UEFI à `0xC9000000`, taille `0x400000`. | `package-boot.py:22-23`, `build-boot-firmware.sh:22` | Marche. Valeurs codées à deux endroits. |
| 3 | Mu UEFI (externe) : UFS, GOP, pilote tactile `B2LTouchDxe`, carte mémoire retouchée par `prepare-boot-firmware.py`. | `scripts/prepare-boot-firmware.py:28-95`, `mu/` | Marche ; FD actuel construit le 2026-11-28 (horodatage de `mu/Build/.../SILICIUM_UEFI.fd`). |
| 4 | XnuLoader : menu (`B2lBootMenu`), lecture du trailer BOOT, validation Mach-O, graine RNG. | `uefi/XnuLoader/XnuLoader.c:459-472`, `BootPayload.c:34-130`, `MachO.c` | Marche. |
| 5 | Mémoire : arène contiguë ≥1 Gio (`B2L_MIN_ARENA`), plages en plus prises seulement dans la mémoire « conventional », page basse pour les CPU secondaires. | `XnuLoader.c:177-272`, `Arena.c`, `Arena.h:6-12`, `common/memory/b2l_ram_ranges.h:13-23` | Marche (≈6,9 Gio d'après README:105). |
| 6 | Device tree Apple construit à la main + `boot_args` v2 + ligne de commande. | `DeviceTree.c:54-234`, `XnuLoader.c:364-391` | Marche ; identité codée (voir P-H4, P-H5). |
| 7 | Sortie UEFI : 8 essais, carrés de progression, saut MMU coupée. | `XnuLoader.c:422-446`, `XnuHandoff.S`, `Progress.c` | Marche. |
| 8 | XNU : `start.s` (patché), carte RAM discontinue, framebuffer réservé `0xCA000000`. | `patches/0022,0023,0028,0031..0033,0049,0050,0055`, `ov/pexpert/pexpert/arm64/B2L.h:13-14` | Marche. |
| 9 | Plateforme : GICv2 `0x10101000/0x10102000`, timer 27, 8 CPU (4×A55, 2×A75, 2×M4), DVFS ACPM, thermique TMU, RTC PMIC. | `B2L.h:30-34`, `xnu/pexpert/arm/pe_fiq.c:80,149`, `xnu/iokit/Kernel/arm/B2LCPU.cpp` | Marche (8/8 CPU, README:104 ; RTC B1L-0207). |
| 10 | Racine : UFS natif → GPT → HFS (USERDATA pour iOS, tranche à 64 Gio pour macOS). | `ov/bsd/dev/b2l_ufs_*.c`, `xnu/bsd/dev/b2l_ufs_disk.c:295-320` | Marche. |
| 11 | Avant launchd : application du cache natif, publication de fichiers dans la racine par le noyau (dylibs, payloads Wi-Fi/BT/audio, apps). | `ov/bsd/kern/b2l_native_cache.c`, `ov/bsd/kern/b2l_userspace_seed.h:141-271`, `b2l_persona_seed.c:98` | Marche. |
| 12 | launchd (arm64e émulé) → backboardd → SpringBoard, avec injection `DYLD_INSERT_LIBRARIES` par le noyau selon le chemin de l'exécutable. | `ov/bsd/kern/b2l_exec_graphics_diag.h:27-160`, `b2l_exec_bluetooth.h:56-57`, `xnu/bsd/kern/kern_exec.c:6796-6797` | iOS : SpringBoard + apps + Wi-Fi + audio + BT (liste) d'après la mémoire de projet et BASELINE. |
| 13 | macOS (double démarrage, B1L-0386+) : 2ᵉ payload dans BOOT, noyau `PLATFORM=MacOSX`, connexion auto, puis WindowServer plante. | `BootPayload.c:86-101`, `XnuLoader.c:380-385`, `xnu/config/MASTER.arm64.b2l.MacOSX` (hors dépôt) | Point le plus loin : connexion auto OK, WindowServer plante (BASELINE « Démarrage »). |

### 2.3 Points précis de la chaîne

- Le menu ne vient pas d'un réglage persistant : l'OS par défaut est lu dans la ligne de commande de l'en-tête Android
  (`BootPayload.c:132-158`), écrite au paquet (`package-boot.py:236`).
- La graine aléatoire : RNG UEFI d'abord, sinon les 256 octets du trailer (même graine à chaque démarrage d'une même image,
  `package-boot.py:278`), sinon `\EFI\B2L\seed.bin` (`XnuLoader.c:87-111`).
- Le loader peut retomber sur `\EFI\B2L\kernel` sur le volume EFI (`XnuLoader.c:305-309`) : chemin hérité, jamais utilisé
  par le paquet actuel (pas de volume ESP, README:148).
- L'état tactile du firmware est copié dans `/chosen` (`TouchHandoff.c:7-26`) ; il dépend du protocole de `B2LTouchDxe`,
  qui n'existe que dans `mu/` (non versionné).

---

## 3. Pilotes et périphériques (hors GPU)

« xnu-only » = le fichier compilé n'existe que dans `xnu/`, pas dans le dépôt.

| Périphérique | Fichiers | État | Problèmes |
|---|---|---|---|
| Plateforme / Platform Expert | `ov/iokit/Kernel/arm/B2LPlatformExpert.cpp` | Marche. NVRAM CHRP en RAM pour macOS seulement dans `xnu/`. | Version `xnu/` = +74 lignes (NVRAM macOS) absentes de l'overlay. Recrée `/product` déjà créé par le loader (`B2LPlatformExpert.cpp:105-140` contre `DeviceTree.c:130`). |
| CPU / SMP | `B2LCPU.cpp:155-322`, `common/smp/*`, `SecondaryEntry.S`, patches 0022/0028-0033/0049/0050 | 8/8 CPU. | `static_assert(MAX_CPUS == 8, "eight-CPU A55/A75/M4 experiment")` (`B2LCPU.cpp:45`) ; `quiesceCPU`/`haltCPU` = `panic` (`B2LCPU.cpp:879-880`). |
| GIC / timer | `B2L.h:30-34`, `xnu/pexpert/arm/pe_fiq.c`, `ov/pexpert/arm/b2l_gic_target.h` | Marche. | Adresses GIC codées dans le loader (`DeviceTree.c:55`) et dans le noyau (`B2L.h:32-33`), vérifiées l'une contre l'autre (`pe_fiq.c:149`). `B2L_COUNTER_HZ` jamais utilisé (`B2L.h:34`). |
| DVFS / ACPM / thermique | `B2LACPM.h`, `B2LThermal.h`, `B2LCPU.cpp:324-636` | Marche (B1L-0028/0207). | Tout est dans `B2LCPU.cpp`. Canal ACPM 5 recopié dans le fil thermique (`B2LCPU.cpp:628`). |
| RTC PMIC (S2MPS19) | `b2l_rtc.h`, `B2LCPU.cpp:371-405`, `B2LPlatformExpert.cpp:184-207` | Marche. | Dépend de `b2l_build_epoch.h`, écrit seulement par `b1l-tools/b1l-build.sh:56` dans `xnu/` ; sans lui l'heure plancher vaut 0 (`B2LPlatformExpert.cpp:189-191`). |
| Console / journaux | `ov/osfmk/arm64/b2l_early.c`, `b2l_log_core.c`, `b2l_persistent_log.c`, `ov/bsd/kern/b2l_diag.c`, `b2l_prof.c`, `xnu/osfmk/console/video_console.c` (+165 lignes) | Console écran + journal persistant dans la fin de SYSTEM + série USB. | `b2l_early.c` : `b2l_diag_line` (B1L-0406) seulement dans `xnu/`. |
| USB device (DWC3, CDC-ACM) | `ov/bsd/dev/redwood_dwc3.c`, `redwood_usb_*.h`, `b2l_exynos9820_usb.c`, `b2l_usb_tools.c`, `b2l_usb_stubs.c`, `ov/iokit/Kernel/arm/B2LUsb.h` | Journal + console sur `/dev/cu.usbmodem01` (B1L-0377). | `redwood_dwc3.c` : 184 lignes de différence entre overlay et `xnu/`. `B2LUsb.h` = sonde lecture seule de l'étape 1 (B1L-0374, `B2LUsb.h:2`), remplacée par `b2l_exynos9820_usb.c` (B1L-0376) mais toujours incluse (`B2LCPU.cpp:27`). |
| Stockage UFS | `ov/bsd/dev/b2l_ufs_{core,transport,disk,aux}.c`, `b2l_ufs_protocol.h` | Marche (lecture/écriture). | Adresse HCI codée `0x13d60000` (`b2l_ufs_transport.c:166`). `b2l_ufs_disk.c` : publication IOMedia macOS seulement dans `xnu/` (`xnu/bsd/dev/b2l_ufs_disk.c:553-561`). |
| HFS | `ov/bsd/b2l_hfs/*`, `scripts/stage-hfs.py`, patches 0002/0003/0037/0102/0110/0111 | Marche. | `xnu/bsd/b2l_hfs/b2l_hfs_encodings_osx.c` compilé mais xnu-only. |
| Écran (DECON/DSIM, S6E3HA9) | `ov/iokit/Kernel/arm/B2LFramebuffer.cpp`, `B2LPanel.h`, `B2LBlit.h`, `xnu/iokit/Kernel/arm/B2LM2Scaler.cpp`, `xnu/bsd/dev/b2l_scaler.c` | Affichage par copie CPU ; luminosité OK (B1L-0373). | DECON `0x19030000`, DMA `0x19070000` (`B2LFramebuffer.cpp:880-881`), DSIM `0x19080000` (`B2LPanel.h:24`) codés. Scaler M2M xnu-only. `B2LFramebuffer.cpp.0312-async` (overlay) et `.0471` (xnu) = copies d'essai. |
| Tactile (sec_ts, HSI2C) | `ov/iokit/Kernel/arm/B2LInput.cpp`, `B2LSecTsParser.c`, loader `TouchHandoff.c`, firmware `B2LTouchDxe` | Marche. | GPIO `0x15850000` et I2C `0x104b0000` codés (`B2LInput.cpp:143,149`). Pilote UEFI hors dépôt. |
| HID (boutons, clavier, système) | `ov/iokit/Kernel/arm/hid/*` (28 en-têtes Apple copiés), `B2LHID.cpp`, `xnu/iokit/Kernel/arm/hid/B2LHIDSystem.cpp` | Marche. | `B2LHIDSystem.cpp` compilé (`xnu/iokit/conf/files`) mais xnu-only. |
| Batterie / chargeur (MAX77705) | `ov/iokit/Kernel/arm/B2LBattery.h` | Marche (B1L-0355). | Version `xnu/` : diagnostic « B2L PWR » chaque seconde pendant 5 min, marqué `shortcut: diagnostic, remove when done` (`xnu/.../B2LBattery.h:406-410`). |
| Lampe / flash | `B2LBattery.h:321-430` (sonde torche) | Partiel. | Logé dans le fichier batterie. GPIO `0x10430000`, `0x10830000`, `0x15C30000` codés (`B2LBattery.h:366,381,421`). |
| Vibreur | `ov/iokit/Kernel/arm/B2LHaptic.h` | Senti au démarrage seulement (mémoire projet). | PWM `0x10510000`, CMU `0x10400000` codés (`B2LHaptic.h:11-12`). |
| Wi-Fi BCM4375 (PCIe) | `ov/iokit/Kernel/arm/B2LWifi.cpp` (2805 l.), `B2LHakiosWLAN.cpp`, `ov/bsd/dev/b2l_hakios_{net,sta,apple80211}.c`, `b2l_wpa.c` | Join, DHCP, DNS, TLS, reconnexion (B1L-0204..0209). | Firmware lu sur SYSTEM `b2l-wifi/fw.bin` (`b2l_userspace_seed.h:222-223`), pas dans Git (bien). Logique portée de `bcmdhd` (`B2LWifi.cpp:1291,1789`) sous en-tête BSD-2 : licence à vérifier (7). |
| Bluetooth (UART) | `ov/iokit/Kernel/arm/B2LBluetooth.cpp`, `b2l_bt_seed.h`, `b2l_exec_bluetooth.h`, `userspace/b2l-bluetool.c`, `b2l_bluetool_payload.h` (613 Ko) | Liste OK ; connexion des écouteurs en cours (mémoire projet). | Broches/UART codées (`B2LBluetooth.cpp:94-95,861-888`). |
| Audio (ABOX, ampli) | `ov/iokit/Kernel/arm/B2LAudio.h` (1148 l.), `b2l_audio_seed.h` | Son joué par iOS (B1L-0278). | 1148 lignes d'implémentation dans un `.h` inclus par `B2LCPU.cpp:24`. Adresses `B2L_AUD_*` (`B2LAudio.h:105-151`). |
| Watchdog | `ov/iokit/Kernel/arm/B2LWatchdog.cpp` | Partiel (README:120). | — |
| KeyStore / AKS | `ov/iokit/Kernel/arm/B2LKeyStore.cpp`, `b2l_aks_core.c` | Développement seulement. | — |
| AMFI / entitlements / sandbox | `ov/bsd/kern/b2l_amfi*.c/h`, `B2LAMFI.cpp`, `B2LEntitlements.cpp`, `b2l_sandbox.c` | Partiel. | `b2l_sandbox.c` : 200 lignes de différence overlay/`xnu/` ; `b2l_amfi.c` : CS_SIGNED macOS seulement dans `xnu/` (`xnu/bsd/kern/b2l_amfi.c:228-232`). |
| Crypto noyau | `ov/libkern/crypto/b2l_aes*.c`, `b2l_md5.c`, BearSSL (`scripts/stage-bearssl.py`), `ov/osfmk/corecrypto/b2l_ccsha1_ltc.c` | Marche. | `corecrypto_sha1.c` copie Apple complète dans l'overlay. |
| Émulation arm64e | `ov/osfmk/arm64/b2l_arm64e_compat.c`, `b2l_compat.c`, `b2l_compat_fast.s`, `xnu/osfmk/arm64/b2l_simd_emul.h`, patches 0006/0009/0010/0014/0108 | Marche (launchd, dyld, services). | `b2l_simd_emul.h` inclus par `xnu/osfmk/arm64/sleh.c:1217` (B1L-0429) mais xnu-only. `b2l_compat.c` : émulation FlagM (B1L-0426) seulement dans `xnu/`. Fichiers PACGA QARMA5/SipHash restés dans `xnu/` alors que retirés du build. |
| Cache natif | `ov/bsd/kern/b2l_native_cache.c`, `common/cache/*`, `uefi/XnuLoader/CacheEfi.c`, scripts `*-native-cache*` | Marche (README:109). | — |
| Media (IOMedia macOS) | `xnu/iokit/Kernel/arm/B2LMedia.cpp` | macOS seulement. | xnu-only. |

---

## 4. Patches noyau par thème

### 4.1 Classement

| Thème | Patches | Remarque |
|---|---|---|
| Machine B2L, build, dépendances | 0001 (2460 l., 40 fichiers), 0051, 0104, 0107 | 0001 mélange config, Makefiles, `start.s`, VM, `arm_init.c`… : trop gros pour être relu. 0104/0107 invalides (P-C2). |
| Racine HFS / VFS | 0002, 0003, 0005, 0037, 0100, 0102, 0103, 0110, 0111, 0113 | 0100..0113 jamais appliqués par un script. |
| Signature / AMFI / identité de code | 0004, 0007, 0012, 0013, 0017, 0019, 0027, 0034, 0036, 0038, 0052, 0058 | 0007 « disable signature enforcement ». |
| Sandbox / MAC / politiques | 0015, 0016, 0018, 0041, 0048 | — |
| arm64e / instructions / caches EL0 | 0006, 0009, 0010, 0011, 0014, 0056, 0101, 0105, 0108, 0109 | 0056 ajoute les fichiers PACGA à `conf/files`, puis `prepare-xnu.sh:80-81` les retire avec `perl` : patch annulé à chaud. |
| SMP / CPU / ordonnanceur | 0022, 0028, 0029, 0030, 0031, 0032, 0033, 0049, 0050, 0053, 0054 | Noms d'essais devenus définitifs : « two-core-startup », « eight-cpu-m4-trial », « first-secondary-panic ». |
| Mémoire | 0023 (cache natif), 0055 (RAM discontinue), 0106, 0112 | — |
| Plateforme / services IOKit | 0020 (KeyStore), 0025 (watchdog), 0026 (persona), 0039, 0040 | Enregistrent des classes dans `KernelConfigTables.cpp`/`conf/files`. |
| Diagnostics (traces, journaux, backtraces) | 0008, 0021, 0024, 0035, 0042, 0044, 0045, 0046, 0047, 0057, 0059 | 11 patches qui ne servent qu'au débogage, toujours compilés. |
| IPC | 0043 | Correctif de durée de vie des droits Mach. |

### 4.2 Ce que les patches ne couvrent pas (vérifié en réappliquant les 73 patches sur `HEAD` dans un dossier temporaire)

- **14 fichiers Apple modifiés dans `xnu/` sans patch ni overlay** : `bsd/kern/kern_core.c` (B1L-0395), `kern_csr.c` (0394),
  `kern_sig.c` (0404/0417/0425), `lockdown_mode.c` (0408), `bsd/vfs/vfs_cluster.c` (0426), `vfs_vnops.c` (0426),
  `osfmk/arm/commpage/commpage_asm.s`, `osfmk/kern/exception.c` (0399/0403), `osfmk/kern/thread.c` (114 lignes,
  0409..0440), `osfmk/mach/arm/vm_param.h`, `osfmk/vm/vm_compressor.c` (0392), `vm_kern.c` (0119..0391), `vm_map.c`,
  `vm_pageout.c` (0425).
- **19 fichiers patchés ont des hunks en plus dans `xnu/`**, par exemple `osfmk/arm64/sleh.c` (B1L-0113, 0200, 0385,
  0429), `bsd/kern/mach_loader.c` (0428, 0430), `osfmk/arm/pmap/pmap.c` (0393, 0396), `bsd/vfs/vfs_syscalls.c` (0407),
  `makedefs/MakeInc.def` (0388), `osfmk/kern/sched_clutch.c` (0319), `pexpert/arm/pe_fiq.c` (0385), `bsd/kern/kern_exec.c`
  (0427), et les `conf/files` (qui listent `B2LMedia.cpp`, `B2LM2Scaler.cpp`, `B2LHIDSystem.cpp`, `b2l_scaler.c`,
  `b2l_hfs_encodings_osx.c`).
- Beaucoup de ces hunks sont sous `XNU_TARGET_OS_OSX` (double démarrage macOS) et cassent la cible iOS
  (`xnu/bsd/kern/mach_loader.c:1766` : `!XNU_TARGET_OS_OSX` dans une expression C, macro non définie pour iPhoneOS).

### 4.3 Fichiers Apple complets dans l'overlay (au lieu de patches)

`IOUserClient.cpp` (185 lignes de différence avec Apple), `sys_generic.c` (129), `kern_event.c` (40),
`corecrypto_sha1.c` (21), `rtsock.c` (12), `sched_rt.c` (8), `OSKext.cpp` (6). `IOUserClient.cpp` est aussi modifié
par le patch 0004 : c'est ce conflit qui arrête `prepare-xnu.sh:74-76` sur un checkout neuf.

---

## 5. Build, scripts, outils, tests, documentation

### 5.1 Build du noyau
- `scripts/build-kernel.sh:20-28` : `make ... TARGET_CONFIGS='DEVELOPMENT ARM64 B2L' PLATFORM=iPhoneOS SDKVERSION=26.5`,
  vérifie le commit xnu (`:10`) et la présence de `B2L.h` (`:13`), prépare libpthread, BearSSL, HFS (`:16-18`).
- Le pipeline réel ajoute `CWARNFLAGS=-w CXXWARNFLAGS=-w` (`b1l-tools/b1l-build.sh:60`) : avertissements inconnus.
- Recette du noyau macOS : **absente** du dépôt et de `b1l-tools` (aucune occurrence de `PLATFORM=MacOSX` dans les scripts) ;
  la config `MASTER.arm64.b2l.MacOSX` n'est que dans `xnu/config/`.

### 5.2 Loader et firmware
- `scripts/build-efi.sh` copie `uefi/` et `common/*` dans le workspace Mu (`:19-22`) puis lance EDK II.
- `scripts/build-boot-firmware.sh` construit le loader, l'injecte (`prepare-boot-firmware.py`), puis le FD. Board par défaut
  `beyond2lte` (`:8`).
- `b1l-build.sh` **ne reconstruit ni le loader ni le FD** : il prend ceux déjà construits dans `mu-work-b1l-touch`
  (`b1l-build.sh:62,66-69`). Les sources du loader dans `mu/B2LXnuPkg/XnuLoader` correspondent au dépôt (vérifié par
  `diff -rq`), mais aucun script ne garantit ce lien.

### 5.3 Paquet `boot.img`
- `scripts/package-boot.py` : BootShim + FD + DTB + trailer `B2LXNU02` (320 o : magic, version, tailles, graine 256 o,
  champ Wi-Fi 32 o), 2ᵉ payload macOS optionnel aligné, contrôle d'arithmétique (`check_boot`, `:130-173`), manifeste.
- Board choisi par `B2L_BOARD` (`scripts/b2l_board.py:21`, défaut `beyond2lte`). `b1l-build.sh` ne le règle pas :
  le dernier manifeste flashé (`beyond2lte-ios/out/b1l-metal-0472/manifest.json`) dit `"device": "beyond2lte"`,
  `"model": "SM-G975F"`, et c'est `Resources/DTBs/beyond2lte.dtb` (S10+) qui est ajoutée (`package-boot.py:211-213`),
  alors que `beyond1lte.dtb` existe et diffère (SHA-1 `62c1ba77…` contre `6c1de716…`).

### 5.4 Flash et journaux (hors dépôt, `b1l-tools/`)
- `b1l-build.sh` : étapes mesa → libs → kernel → package → system → boot, statut dans `~/Developer/s10-port/progress/`.
  Travaille sur `R=$S/beyond2lte-ios` (`:21`), le dépôt d'origine, pas le worktree.
- `flash-boot.sh` : gardes (TWRP, root, `SM-G973F`, `sda14`, 57 671 680 o, non monté), push, hash, `dd`, relecture
  (`flash-boot.sh:3-11`). Série `RF8M41AJVRX` codée (`:3`).
- `flash-delta.sh`, `system-add-fast.sh`, `hash-device.sh`, `flash-chunked.sh`, `pull-*.sh` : même série codée,
  `sda25` (SYSTEM) et `sda34` (USERDATA) codés.
- Scripts ponctuels abandonnés : `install-b1l-0011-root.sh`, `install-b1l-0012-root.sh`, `install-b1l-0013-apps.sh`,
  `install-b1l-0018-native-apps.sh`, `m5-progress.sh`, `m6-*-progress.sh`, `ipsw-progress.sh` (chemin absolu d'IPSW).
- Journaux : `b1l-tools/b2l-usb.py` (série USB), `scripts/pull-b2l-log.py`, `scripts/pull-b2l-unified-logs.py`,
  `scripts/b2l-log-region.py`, `scripts/decode-b2l-diag.py`.

### 5.5 Tests
- 83 scripts, 45 passent, 38 échouent (BASELINE). Causes vérifiées dans `out/test*-*.log` :
  `test_package_boot.py` → `ModuleNotFoundError: b2l_board` ; `test-secondary-entry.py:9-10,77` et
  `test-cpu-entry-guard.py:67` → `/opt/homebrew/...` absent ; `test-ram-ranges.py:101` → `/Users/orhuntx/...` et
  `out/build-env-0063` ; `test_early_console.py` attend un argument.
- `scripts/test-loader.sh` est le seul lanceur, pour le loader seulement.

### 5.6 Documentation
- `README.md` arrêté à la build 0100 : « Current installed checkpoint: **0100** » (`README.md:24`), S10+ SM-G975F (`:3-4`),
  « no working WiFi » (`:123`), « No working Bluetooth… audio » (`:124`), « USB / ADB Recovery only » (`:125`),
  « GPU acceleration Not implemented » (`:112`). Tout cela a changé depuis (Wi-Fi 0204+, audio 0278, BT 0281, USB 0377).
- `docs/build.md:5` : « Apple Silicon Mac, Xcode 27.1 » ; la machine est un i7-7500U (BASELINE). `docs/build.md:22-24` dit
  que `prepare-xnu.sh` applique « patch 0001 » seulement.
- Notes de build dans le dépôt : `build-0001..0100`, `build-b1l-0138`, `build-b1l-140..209` (numérotation sur 3 chiffres
  mélangée). Hors dépôt : jusqu'à `build-b1l-0387`. **B1L-0388 à B1L-0472 n'ont aucune note.**
- `docs/dualboot-macos.md` cité par `XnuLoader.c:381` et `b1l-build.sh:13` n'existe que dans `docs-ext/`.
- `docs/source-policy.md:10` interdit les numéros de série dans le dépôt, mais ils y sont (P-C5).

---

## 6. Problèmes classés par gravité

### Critique

- **P-C1. Le dépôt ne sait pas reconstruire le noyau flashé.**
  - 7 fichiers compilés n'existent que dans `xnu/` (ignoré par Git) : `iokit/Kernel/arm/B2LMedia.cpp`,
    `B2LM2Scaler.cpp`, `hid/B2LHIDSystem.cpp`, `bsd/dev/b2l_scaler.c`, `bsd/b2l_hfs/b2l_hfs_encodings_osx.c`,
    `osfmk/arm64/b2l_simd_emul.h` (inclus par `xnu/osfmk/arm64/sleh.c:1217`), `config/MASTER.arm64.b2l.MacOSX`.
  - 14 fichiers Apple modifiés et 19 fichiers patchés avec des hunks en plus (4.2).
  - 11 fichiers de l'overlay diffèrent de `xnu/` (`B2LPlatformExpert.cpp`, `B2LBattery.h`, `B2LSurface.cpp`,
    `B2LMetalAccel.cpp`, `b2l_compat.c`, `b2l_early.c`, `b2l_sandbox.c`, `b2l_amfi.c`, `sys_generic.c`, `b2l_ufs_disk.c`,
    `redwood_dwc3.c`).
  - Cause visible : `b1l-build.sh:54` ne recopie que 2 en-têtes de l'overlay vers `xnu/` ; le reste est modifié
    directement dans `xnu/`.
- **P-C2. Patches 0104 et 0107 invalides.** Hunks `@@` sans numéros (`patches/0104-b2l-mali-service-build.patch:4,9`,
  `patches/0107-b2l-metal-accel-build.patch:4`) : `patch` répond « I can't seem to find a patch in there ».
- **P-C3. `prepare-xnu.sh` échoue et contient des contournements.**
  - Conflit overlay/patch sur `IOUserClient.cpp` (`prepare-xnu.sh:74-76` + `patches/0004`).
  - Patch 0056 annulé par `perl` (`:80-81`).
  - Patches 0100..0113 absents de la liste (`:10-69`).
  - Message « Prepared » affiché avant la copie SMP (`:90` puis `:92-98`).
  - Les copies `.orig`, `.0312-async` et `.before-*` de l'overlay sont copiées dans `xnu/` par `rsync` (`:79`).
- **P-C4. Build iOS cassé.** `XNU_TARGET_OS_OSX` utilisé comme valeur C dans `xnu/bsd/kern/mach_loader.c:1766,1828`
  (échec à 343 s, BASELINE).
- **P-C5. Données personnelles dans Git.**
  - Photo du propriétaire : `userspace/wallpaper/fond-proprietaire.jpg`, `fond-proprietaire-0125.jpg`, intégrée au dylib
    par `scripts/build-springboard-dylib.py:11-17`. Le tableau `ov/bsd/kern/b2l_springboard_payload.h` (3 Mo, + 3 copies
    `.before-*`) contient la section `__b2l_wall`. Pas de GPS dans les EXIF (vérifié).
  - Numéros de série : `RF8M41AJVRX` (S10 actuel) dans `docs/build-b1l-0138.md:5` et `docs/plan-pilotes-b1l.md:134` ;
    `R58M33609TR` dans `scripts/pull-b2l-unified-logs.py:23`, `docs/unified-log-export.md:4` et
    `docs/build-0053/0064/0065/0068/0069.md`.
  - Pas d'IMEI ni de vraie MAC trouvés (le seul motif MAC est `02:00:00:00:00:01`, factice,
    `tests/test_package_boot.py:103,114`).

### Haute

- **P-H1. Mauvaise identité de carte au paquet.** `b1l-build.sh` n'exporte pas `B2L_BOARD`, donc `package-boot.py` ajoute la
  DTB du S10+ et écrit `SM-G975F` dans le manifeste (5.3). Le DT du loader dit aussi `compatible = "samsung,beyond2lte"`
  (`DeviceTree.c:83`), `board-config = "beyond2lte"` (`:133`), `firmware-version "beyond2lte-ios EFI loader"` (`:118`).
- **P-H2. Le firmware et l'outillage ne sont pas dans le dépôt.**
  - `mu/` a 34 modifications non commitées, dont `Platforms/Samsung/beyond1ltePkg/Drivers/` (pilote `B2LTouchDxe`, dont
    dépend `TouchHandoff.c`), `beyond2ltePkg/`, `MemoryMapLib.c`, `DXE.inc`.
  - `prepare-boot-firmware.py` modifie les sources Mu par remplacement de texte (`:17-95`) : fragile si Mu change.
  - `b1l-tools/` n'est pas versionné ; il pointe vers `beyond2lte-ios` et non vers le worktree (`b1l-build.sh:21`).
- **P-H3. `B2LCPU.cpp` fait tout.**
  - SMP + PSCI + mesures + ACPM DVFS + RTC + thermique + sonde GPU et « first job » Mali (`B2LCPU.cpp:637-788`).
  - Il inclut les implémentations audio, batterie, vibreur et USB (`B2LCPU.cpp:24-27`), qui sont écrites dans des `.h`
    (`B2LAudio.h` 1148 l., `B2LBattery.h` 499 l.).
  - Même schéma côté BSD : `b2l_persona_seed.c:98` inclut `b2l_userspace_seed.h`, qui inclut 7 autres en-têtes de code.
- **P-H4. Adresses SoC codées en dur et répétées, sans table centrale.**
  - PMU `0x15860000` défini 6 fois (`B2LWifi.cpp:87`, `B2LAudio.h:105`, `B2LUsb.h:16`, `b2l_usb_tools.c:680`,
    `b2l_exynos9820_usb.c:26`, `b2l_mali_core.c:222`).
  - PERI0 `0x10430000` : 4 définitions + 1 littéral (`B2LWifi.cpp:46`, `B2LAudio.h:124`, `B2LBluetooth.cpp:95`,
    `B2LBattery.h:366`, `DeviceTree.c:56`). ALIVE `0x15850000` : 5 endroits, dont `B2LInput.cpp:143`.
  - Littéraux bruts : `b2l_ufs_transport.c:166`, `B2LCPU.cpp:731`.
  - RAM : `Arena.h:9-10` et la liste `b2l_ram_ranges.h:13-23`, framebuffer `B2L.h:13`.
  - Le device tree est construit à la main (`DeviceTree.c:54-234`) au lieu d'être tiré de la DTB du téléphone.
- **P-H5. Ligne de commande du noyau codée dans le loader** (`XnuLoader.c:382-391`) :
  - Elle contient des options mortes : `b2l_pacga_siphash=1` n'est lu par aucun code de `xnu/` (0 occurrence de
    `"b2l_pacga_siphash"`), et le code SipHash est retiré du build (`prepare-xnu.sh:80`).
  - La tranche macOS est figée : `b2l_root_off_gib=64 b2l_root_gib=64` (`:384`).
  - Seul moyen de la changer : recompiler le loader puis le FD.
- **P-H6. Le noyau écrit dans la racine et injecte des dylibs selon le nom des processus.**
  - `b2l_userspace_seed.h:141-271` publie des fichiers dans `/usr/local`, `/System/Library/Extensions`,
    `/System/Library/LaunchDaemons`, dont d'anciens jeux GPU (`b2l-gl-v9`, `b2l-metal-v5`, `B2LMetalV3`, `v169`).
  - `b2l_exec_graphics_diag.h` ajoute `DYLD_INSERT_LIBRARIES` (`:80-81,125,156`), alors que son en-tête dit
    « Diagnostic environment only: no loader, trust or entitlement changes » (`:3`).
  - 37 tests sur des noms de processus dans le noyau (`strcmp(... "backboardd")`…), par exemple `B2LSurface.cpp:53,445`,
    `IOUserClient.cpp:2862`, `b2l_diag.c:45-48`.
- **P-H7. Tests cassés et non portables.** 38/83 échouent (5.5) ; chemins `/opt/homebrew` dans
  `tests/test-secondary-entry.py:9-10`, `tests/test-cpu-entry-guard.py:67`, `tests/arm64e/core/generate-fixtures.py:21`,
  `scripts/package-boot.py:190`, `scripts/audit-kernel-rcpc.py:7`, `scripts/pull-b2l-unified-logs.py:428`. Or la machine
  n'a pas Homebrew (mémoire projet).
- **P-H8. Documentation fausse ou absente** (5.6) : README à 0100 et S10+, build.md sur une autre machine, 0388..0472 sans
  note, `dualboot-macos.md` hors dépôt, recette macOS absente.

### Moyenne

- **P-M1. 246 copies de sauvegarde suivies par Git** (`xnu-overlay` 119, `userspace` 99, `uefi` 15, `scripts` 7, `tests` 5,
  `patches` 1). Plus `ov/bsd/kern/*.orig` (2), `B2LFramebuffer.cpp.0312-async`, `B2LMaliService.cpp.0309-diag`.
  Dans `b1l-tools/` : `b1l-build.sh.before-*`, `b2l-usb.py.before-*` (5), `watch-build.sh.before-0425`.
- **P-M2. Code mort ou d'essai encore compilé ou embarqué.**
  - `B2LUsb.h` (sonde de l'étape 1, toujours incluse, `B2LCPU.cpp:27`).
  - `uefi/BootSurvey` (construit, jamais embarqué).
  - `xnu/osfmk/arm64/b2l_pacga_qarma5*.{c,h,s}` et `xnu/bsd/kern/b2l_pacga_siphash.c` (plus compilés).
  - `B2L_COUNTER_HZ` jamais utilisé (`B2L.h:34`).
  - Lecture `\EFI\B2L\kernel` (`XnuLoader.c:305-309`) et magic `B2LXNU01` (`BootPayload.c:77-81`, `package-boot.py:145`).
  - Diagnostic batterie « remove when done » (`xnu/.../B2LBattery.h:407-408`, commentaire ligne 408).
  - 11 patches de diagnostic (4.1).
- **P-M3. Fichiers Apple complets dans l'overlay** au lieu de patches (4.3).
- **P-M4. `b1l-build.sh` fragile.**
  - `set -uo pipefail` sans `-e` (`:14`) : `cp`, `echo >` et `touch` des lignes 54-57 ne sont pas vérifiés.
  - Le paquet échoue si le noyau ne contient pas la chaîne du jeu Metal (`:63-65`), ce qui lie le noyau à l'outil GPU.
  - La partition SYSTEM est écrite à chaque build (`:72`).
  - Les chemins d'outils sont codés : KDK (`:58`), env mamba (`:62`).
- **P-M5. Doublons.**
  - `common/memory/b2l_ram_ranges.h` = `ov/pexpert/pexpert/arm64/b2l_ram_ranges.h`.
  - `beyond1lte-8g-dt.json` = `beyond2lte-8g-dt.json` (deux fichiers identiques présentés comme deux relevés).
  - `FD_BASE`/`FD_SIZE` dans `package-boot.py:22-23` et `build-boot-firmware.sh:22`.
  - `/product` créé par le loader puis complété par le noyau (P-H4).
  - Tests répartis entre `scripts/test-*.sh` et `tests/`.
- **P-M6. Incohérences doc/code.**
  - README:123 dit que le loader fournit la vraie MAC Wi-Fi, mais `b1l-build.sh:66-69` ne passe pas `--wifi-mac-file`.
  - `B2L.h:3` dit « GICv2 and 26 MHz counter are described by the stock DTB » ; XNU reçoit le DT du loader.
  - Bannière du loader « (eight CPU, M4 trial) » (`XnuLoader.c:291`).
  - `B2LXnuPkg.dsc:11-12` et `BoardDisplay.h:5-6` décrivent le panneau du S10+.
- **P-M7. Nom du projet trompeur.** Tout s'appelle `b2l`/`beyond2lte` (S10+) alors que la cible est `beyond1lte`
  (README:3-4, `package-boot.py:264`, `DeviceTree.c:83`).
- **P-M8. Avertissements coupés** (`-w`, `b1l-build.sh:60`) : impossible de savoir si le code en produit.
- **P-M9. Chemins absolus propres à la machine dans le dépôt** : `tools/scan-isa.py:17-18` (`/Users/mathis/...`),
  `tests/test-ram-ranges.py:101` (`/Users/orhuntx/...`), et les `$HOME/Developer/s10-port/...` des scripts GPU
  (`scripts/build-mesa.sh:12-13`, `build-gl.sh:10-12`…, zone GPU, cités pour mémoire).

### Basse

- **P-L1.** Scripts sans référence : `scripts/make-board-platform.py` (or c'est lui qui fabrique `beyond1ltePkg`),
  `scripts/b2limg-to-png.py`, `tools/derive-eagl-slots.py`.
- **P-L2.** `b2l_board.py` garde des numéros de partition (`sda31`, `sda34`, `b2l_board.py:12-15`) ; `b1l-tools` en garde
  d'autres (`sda14`, `sda25`) : deux sources pour la carte des partitions.
- **P-L3.** La graine du trailer est la même à chaque démarrage d'une même image, si le RNG UEFI manque
  (`package-boot.py:278`).
- **P-L4.** `quiesceCPU`/`haltCPU` paniquent (`B2LCPU.cpp:879-880`). C'est voulu (pas de veille), mais rien ne l'explique
  ailleurs que dans README:122.

---

## 7. Questions ouvertes

1. S-Boot ou Mu UEFI lisent-ils la DTB ajoutée en fin de « noyau » Android ? Si oui, le S10 démarre-t-il avec la DTB du
   S10+ depuis le début du port B1L (P-H1), et est-ce sans effet ?
2. Comment le noyau macOS est-il construit (commande exacte, `MASTER.arm64.b2l.MacOSX`, dossier `out/xnu-macos-0421`) ?
   Rien dans le dépôt ni dans `b1l-tools`.
3. Quelle version exacte du loader est dans le FD flashé ? Le FD date du 2026-11-28 12:10 et `XnuLoader.c.before-0397`
   montre un changement en B1L-0397 ; aucun script ne relie les deux.
4. `B2LM2Scaler.cpp` / `b2l_scaler.c` (scaler M2M) relèvent-ils de l'affichage (ma zone) ou du GPU ? Je les ai classés
   affichage.
5. Licences : `B2LWifi.cpp` reprend la structure de `bcmdhd` (GPL) sous en-tête BSD-2 (`B2LWifi.cpp:1291,1789`) ;
   `redwood_dwc3.c` vient de Jesvi-iOS (APSL 2.0, `redwood_dwc3.c:1`) ; les en-têtes `hid/` sont des copies Apple. Faut-il
   une revue de compatibilité avant publication (mémoire : dépôt public `ios-b1lte`) ?
6. Le `product-id` D94 de 20 octets (`B2LPlatformExpert.cpp:132-133`) vient d'un device tree Apple : peut-on le publier ?
7. Le canal ACPM 5 est utilisé par le fil thermique (`B2LCPU.cpp:628`) et, d'après ses commentaires, par le DVFS GPU
   (`b2l_mali_core.c:8,37`). Y a-t-il un verrou commun ? Non trouvé dans `B2LCPU.cpp`/`B2LACPM.h`.
8. Les anciens jeux GPU publiés à chaque démarrage (`b2l-gl-v9`, `b2l-metal-v5`, `B2LMetalV3`, `v169`,
   `b2l_userspace_seed.h:141-183`) sont-ils encore utilisés ? (à croiser avec l'agent GPU)
9. Les modifications de `mu/` (34 fichiers) doivent-elles entrer dans le dépôt (sous forme de patches Mu), ou dans un fork ?
10. `RF8M41AJVRX` et `R58M33609TR` : faut-il réécrire l'historique Git pour les enlever (interdit par le brief sans accord),
    ou seulement les retirer des fichiers à partir de maintenant ?
11. Quel est l'état réel de B1L-0388..0472 côté iOS (régressions éventuelles dues aux hunks macOS sous `XNU_TARGET_OS_OSX`) ?
    Aucune note de build ne le dit.
