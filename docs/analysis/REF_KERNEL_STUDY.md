# Étude du dépôt de référence noyau : hakios-xnu-kernel

- **Dépôt étudié** : `/Users/mathis/Developer/s10-port/references/hakios-xnu-kernel` (clone de `https://github.com/oosexgang/hakios-xnu-kernel`)
- **Commit exact** : `e72c3edd61e1fde30a1588fabdfb6c00b97b861e` (branche `common`, 2026-12-03 18:19 +0300, « Documentation/drivers.md: the system's sleep and XTRA »), 2445 commits sur `common`.
- **Licence** : double. Ce qui étend XNU (`kernel/overlay/`, `kernel/patches/`, `arch/arm64/kernel/`, `arch/arm64/include/`, `arch/arm64/configs/xnu/`, `crypto/`, `fs/`, `security/`) + `userland/`, `arch/arm64/boot/` (ex-`xnuloader/`), `kernel/deps/` → **APSL-2.0** (`LICENSES/other/APSL-2.0`). `tools/`, `workbench/`, `arch/arm64/boot/dts/`, `bench`, `build.config.*`, la doc → **MIT** (`LICENSES/preferred/MIT`). Source : `NOTICE.md:3-17`. Détail en §9.
- **Ancienne copie locale** : `~/Developer/s10-port/hakios-xnu-kernel` = `63fc2b4` (2026-11-06) = tête actuelle de la branche `main`, qui **n'a aucun ancêtre commun** avec `common` (`git merge-base origin/common origin/main` vide). `common` est une réécriture complète démarrée le 2026-10-27 (`62f74c69`).
- **Étude en lecture seule** : rien n'a été modifié dans les dépôts ; ce fichier est la seule écriture.

---

## 1. Architecture du dépôt

Le dépôt est rangé « comme Linux / un noyau Android » (`Documentation/layout.md:1-5`). Le tableau de correspondance dépôt → arbre XNU est **une seule table** : `OVERLAY_PLACES` dans `kernel/lib.sh:20-32`.

| Dossier | Dans l'arbre XNU | Rôle | Réf. |
|---|---|---|---|
| `arch/arm64/boot/` | — | Le chargeur UEFI (`loader.c` + `src/*.c`, ex-`xnuloader`), `mkpayload.py` (payload « XNUP »), `mkboot.py` (boot image Android), `mkidentity.py` | `arch/arm64/boot/README.md` |
| `arch/arm64/boot/dts/` | — | Les cartes : `_template/`, `qemu-virt/`, `redmi-note-10-je/` ; les téléphones sont des « paquets » apportés depuis une branche `devices` | `arch/arm64/boot/dts/README.md` |
| `arch/arm64/kernel/` | `osfmk/arm64/` | PSCI SMP, GICv3, idle, émulation arm64e (`a64emu.c`), retour au chargeur (`loader_return.c`), profileur, PAC standard (`pac_std_asm.h`) | `kernel/lib.sh:21` |
| `arch/arm64/include/pexpert/` | `pexpert/pexpert/arm64/` | En-tête machine `BCM2837.h` | `kernel/lib.sh:25` |
| `arch/arm64/configs/` | `config/` (pour `xnu/`) | `*_defconfig` = jeux de boot-args par type de run ; `kconfig/*.config` = fragments Kconfig ; `xnu/MASTER.arm64.bcm2837` | `kernel/lib.sh:26` |
| `arch/arm64/tools/` | — | `pacstrip.c` (réécriture PAC→identité), `a64census.c` | `arch/arm64/tools/pacstrip.c:1-30` |
| `drivers/board/`, `drivers/iokit/` | `bsd/dev/board/`, `iokit/Kernel/` | ~80 pilotes Qualcomm + remplaçants des kexts fermés (`Mini*.cpp`, `Board*.cpp`, `GenericARMPE.cpp`) | `kernel/lib.sh:28-29` |
| `include/board/`, `include/external/` | `bsd/sys/board/`, `EXTERNAL_HEADERS/` | En-têtes partagés avec l'espace utilisateur ; en-têtes des parties fermées (TrustCache, CoreEntitlements) | `kernel/lib.sh:30-31` |
| `fs/apfs/`, `fs/ramfs/` | `bsd/miscfs/apfs/`, `…/ramfs/` | APFS maison lecture/écriture, FS en RAM pour `/private/var` | `kernel/lib.sh:23-24` |
| `crypto/`, `security/amfi/` | `osfmk/minicrypto/`, `libkern/amfi/` | Fournisseur crypto à la place de corecrypto ; remplaçant AMFI | `kernel/lib.sh:22,27` |
| `kernel/overlay/` | mêmes chemins | Les 4 fichiers qui ne vont nulle part ailleurs : `bsd/kern/kern_minimac.c`, `memory_floor.h`, `sandbox_blastdoor.h`, `bsd/pthread/pthread_kext_static.c` | `find kernel/overlay` |
| `kernel/patches/` | — | 7 patchs **par thème** sur les fichiers d'Apple + `series` (table fichier→patch) | `kernel/patches/README.md` |
| `kernel/` (scripts) | — | `UPSTREAM`, `assemble.sh`, `export.sh`, `verify.sh`, `import-patch.sh`, `syntax-check.sh`, `build.sh`, `env.sh`, `deps/`, `host/`, `iig-impl/`, `lx/` (ath11k via LinuxKPI) | `kernel/README.md` |
| `components/` | — | Sous-systèmes Darwin : `metal` (454 fichiers, dont `plugin/` = hakios-metal), `apple-id`, `sep`, `camera`, `audio`, `brightness`, `wallpaper`, `statusbar`, `tweaks`, `location` ; `upstream.dts` = toutes les dépendances externes épinglées | `Documentation/layout.md` |
| `darwin/` | — | Outils IPSW → images (`tools/unpack.sh`, `mkimage26.py`, `fips26.py`, `aea.py`, `boot26.py`) et bibliothèques injectées (`userland/inject_*.c`, `inj26.sh`) | `darwin/README.md` |
| `init/`, `lib/libmini/` | — | `stage0`, `init` (PID 1 avant launchd), `var_store` ; mini libc | `Documentation/layout.md` |
| `userland/` | — | Génération précédente (HakiOS) encore utilisée : plug-in audio, device Metal, compilateur AIR→NIR, outils APFS | `NOTICE.md:9-10` |
| `tools/` | — | ~30 outils Python/sh : `boards.py`, `boardfile.py`, `devicetree.py`, `device.py`, `image.py`, `kconfig.py`, `gen_headers.py`, `bootargs.py`, `defconfig.py`, `logcheck.py`, `identity.py`, `check-publishable.sh`, `qemu-kernel.sh`… | `tools/README.md` |
| `workbench/` | — | ~120 tests sans téléphone : pilotes compilés tels quels contre des modèles matériels (`*_model.h`, `fakekernel/`), chargeur sous QEMU+UEFI, outils, mutation testing (`mutants.py`, `mutate.sh`) | `workbench/README.md` |
| `bench` (script) | — | Le téléphone sur le banc : chargeur résident, envoi d'images, run, récupération du journal | `bench:1-45` |
| `scripts/` | — | Lancés à la main : `setup-macos.sh`, `setup-ubuntu.sh`, `release.sh`, `tests-for.py`, `new-driver.py`, `phone-day.sh`, `phone-ready.py` | `ls scripts` |
| `samples/` | — | `device-repo/` (dépôt d'un téléphone), `my_defconfig` | `Documentation/layout.md` |
| `Documentation/` | — | ~30 pages (architecture, porting, building, boot-args généré, drivers, chipsets, kconfig, troubleshooting…) | `Documentation/README.md` |

### Cibles (appareils / SoC)

- **Uniquement Qualcomm Snapdragon** sur `common` : « Qualcomm phones and QEMU » (`README.md:3-4`). Les pilotes « communs » visent « every Qualcomm chip since the SDM845 » (`Documentation/chipsets.md:3-4`).
- Téléphones cités : **Renoir** (Snapdragon 780G / SM7350, home screen Darwin 27.2, `README.md:35`), **Redwood** = POCO X5 Pro (SM7325 ; paquet tenu hors dépôt, `README.md:60-61`), **Redmi Note 10 JE** (SM4350, ajouté par un contributeur externe le 2026-12-02, `9ea8984c`, `1e220ac3`, `842de65b`).
- **QEMU `virt`** (cortex-a76, GICv3, 6 Go) : `build.config.qemu:12-17`.
- **Aucun Exynos** : `git grep -i exynos` ne renvoie rien en dehors du CHANGELOG (seules occurrences « Samsung » = capteurs photo S5K, `drivers/board/camera.c:6,44`).
- **MediaTek** : branche séparée `origin/mtk` (7 commits, 2026-11-06→10, `a9627984`), Infinix Hot 20, **Helio G85 / Mali-G52 MC2**, XNU **8796** (iOS 16.5), chargeur `mtkloader/`, pilote Mali noyau `xnu/files/bsd/dev/redwood_mali.c` + `xnu/files/iokit/Kernel/RedwoodMali.cpp`, Mesa **panfrost** + Metal AIR→NIR (`git show origin/mtk:README.md`). Ancienne structure (gros patch unique `xnu/redwood.patch`).
- Autres branches : `main` (ancienne génération, 1039 commits, figée au 2026-11-06), `legacy-hackios` (2026-10-26), `gpu-redwood` (2026-12-02, base `d07af09f`), `opencore` (2026-11-30, `2f499c11` : `tools/opencore.sh`, boot via OpenDuet sans portage Mu par téléphone). La branche `devices` citée dans `arch/arm64/boot/dts/README.md` **n'existe pas** dans `git ls-remote` (voir Questions ouvertes).

---

## 2. Build

### Points d'entrée
- **`Makefile` unique** (`make` liste les cibles, `Makefile:9-35`) : `check` (= `lint boards-check kconfig-check docs-check test`, `Makefile:37-38`), `kernel`, `kernel-check` (lien complet avec LLVM, warnings affichés), `loader`, `image`, `images`, `phone FROM=URL`, `qemu`, `verify-kernel`, `syntax-kernel`, `analyze-kernel`, `docs`, `changed`, `new-driver`, `release`, `day`, `ready`, `logcheck`.
- **`build.config.*`** façon noyau Android : `common` (lu par tous), `arm64` (noyau), `arm64.llvm`, `loader`, `qemu`, `darwin27`, `bench`, `release`. Chaque valeur est surchargeable par l'environnement (`build.config.common:1-5`).

### Paramètres noyau
- `KERNEL_CONFIG=DEVELOPMENT` (`build.config.common:13`), `BUILD_WERROR=0`, `BUILD_LTO=0`, SDK `iPhoneOS16.5` (`build.config.common:20`).
- `MACHINE_CONFIG=BCM2837` (`build.config.arm64:11`) : la machine Apple la plus neutre ; « everything of a phone comes from its board file ». `XNU_ARCH=arm64` (pas arm64e, `build.config.arm64:14`). `KCONFIG_FRAGMENTS=hakios` (`build.config.arm64:19`).
- `XNU_CPU_FLAGS=-march=armv8.2-a -mtune=cortex-a78 -D__ARM_ARCH_8_2__=1` (`kernel/env.sh:43`) : CAS/LSE, UAO, FP16, et **requis par l'ordonnanceur Edge** (commit `17101b57`).
- Objet produit : `../xnu-12377-hakios/BUILD/obj/mach.development.bcm2837` (`Makefile:172`).

### Comment XNU est récupéré, patché, compilé
1. **`kernel/UPSTREAM`** épingle `xnu-12377.121.6`, commit `ac9718fb1af618d5ce8678d0dc6e8a58f252216f` — **le même commit que notre port**. `assemble.sh` refuse tout autre commit.
2. **`kernel/assemble.sh`** crée un arbre git à côté du dépôt : tag `upstream` (Apple), tag `assembled` (+ overlay + patchs), branche `hakios` de travail (`kernel/lib.sh:10-14`). L'arbre assemblé est calculé dans un index git séparé sans toucher l'arbre de travail (`kernel/lib.sh:131-150`).
3. **`kernel/export.sh`** fait l'inverse : reprend l'arbre modifié → `overlay/` + régénère les 7 patchs selon `patches/series` ; **s'arrête si un fichier Apple modifié n'est revendiqué par aucune ligne** de `series` (`kernel/README.md`, « Working on the kernel »). Les patchs ne sont **jamais édités à la main** (`kernel/patches/README.md:3-6`).
4. **`kernel/verify.sh`** : aller-retour assemble→export identique octet pour octet (exécuté en CI).
5. **`kernel/build.sh`** (`kernel/build.sh:2-16`) : (1) arbre assemblé/mis à jour ; génère `board_table.h` et `kconfig.h` via `tools/gen_headers.py`, n'écrit que si changé (`:65-72`) ; (2) dépendances Apple + outils hôtes (`kernel/deps/stage1.sh` : mig, tcsh, unifdef, libdispatch/firehose, libpthread, AvailabilityVersions — tous épinglés dans `components/upstream.dts`) ; (3) en-têtes exportés puis `libfirehose_kernel.a`/`libpthread_kext.a` ; (4) noyau. Outils Mach-O : Xcode (macOS), cctools theos, ou LLVM (`ld64.lld`, `build.config.arm64.llvm`). Build macOS natif depuis `5f66acc5` (2026-11-20) ; `make setup-macos` vérifie Xcode + **Homebrew** (`build.config.arm64.llvm:8-12` utilise `brew --prefix llvm`).
6. **`kernel/syntax-check.sh`** : compile seulement les fichiers ajoutés avec le clang de la machine (types, formats printf) — sans chaîne Darwin, en quelques secondes ; `syntax-check.skip` liste les exceptions.

### Kconfig / defconfig
- `Kconfig` racine + `drivers/board/Kconfig` (`Kconfig:1-12`) : **tous les pilotes sont compilés**, Kconfig décide seulement lesquels sont *démarrés* (`drivers/board/drivers.c`). Fragments : `hakios`, `phone`, `qemu`, `bringup` (`arch/arm64/configs/kconfig/`). `tools/kconfig.py` + `tools/gen_headers.py` → `kconfig.h` (`CONFIG_X 0/1`). Introduit le 2026-11-17 (`abc19fb9`, `96f852b3`, `c7751cf4`).
- `*_defconfig` = **jeux de boot-args** par run (`phone_first`, `phone_look`, `phone_metal`, `phone_ufs_check`, `phone_perf`, `phone_bt`, `debug`…), avec `include` (ex. `arch/arm64/configs/phone_first_defconfig:1-19` : `include debug`, `cpus=1`, tout le reste `=0`). Introduit le 2026-11-16 (`bf16891a`).

### Chargeur
- `arch/arm64/boot/build.sh` : clang `aarch64-unknown-windows` + `lld-link`, PE UEFI autonome, **sans EDK2**, base `0xA1000000` (`build.config.loader:11-15`), reproductible ; une seule unité de compilation (`arch/arm64/boot/loader.c:22-61`).

---

## 3. Chaîne de démarrage

```mermaid
flowchart TD
    A["Bootloader constructeur<br/>(fastboot boot / ABL)"] --> B["UEFI<br/>Mu-Silicium, U-Boot Redwood<br/>ou OpenDuet (branche opencore)"]
    B --> C["loader.efi (arch/arm64/boot)<br/>banner, GOP, watchdog HV"]
    C -->|"fb_base GOP == board.fb-base ?"| D["struct platform<br/>(platforms.h généré)"]
    C --> E{"payload XNUP<br/>à PAYLOAD_BASE ?"}
    E -->|non| F["Récupération USB<br/>(serveur fastboot)"]
    F -->|"download + run"| G
    E -->|oui| G["run_kernel()<br/>fenêtre RAM, segments Mach-O,<br/>fixups/PAC, ramdisks"]
    G --> H["Device tree Apple écrit de zéro<br/>+ identité iPhone (identity.h / payload)<br/>+ /chosen/darwin-board"]
    G --> I["boot_args (ligne 1024 o)<br/>board + defconfig + run"]
    H --> J["XNU (BCM2837, arm64, DEVELOPMENT)"]
    I --> J
    J --> K["hakios_board() : ligne de board_table.h<br/>par /chosen/darwin-board"]
    K --> L["bsd_init → hakios_drivers_init()<br/>pilotes si feature + boot-arg"]
    L --> M["root = md0 (APFS en RAM)<br/>/private/var ramfs ou APFS flash"]
    M --> N["launchd → backboardd → SpringBoard"]
    J -. "panic / fin / timer" .-> O["loader_return : retour au chargeur<br/>avec msgbuf + panic + kprintf"]
    O --> F
```

### Étapes détaillées (avec sources)
1. **Entrée UEFI** (`arch/arm64/boot/loader.c:63-131`) : watchdog UEFI coupé, bannière, impression `CurrentEL/MIDR/MMFR0/CNTFRQ` (`:76-77`), localisation GOP.
2. **Reconnaissance de la carte par l'adresse du framebuffer** : boucle `platforms[i]->fb_base == SCREEN.base` (`loader.c:88-91`) ; inconnu ⇒ profil QEMU.
3. **Watchdog hyperviseur** (`src/watchdog.c`) puis `parse_payload()` ; sans payload ⇒ **mode récupération USB** au lieu d'un reset (`loader.c:104-120`, commit `7b791312`, 2026-11-21).
4. **Choix de la fenêtre mémoire** (`src/window.c`) : plus grand bloc libre de la carte UEFI, aligné 32 Mo (`BASE_ALIGN`), plafonné à 7,75 Go (`MAX_MEM_SIZE`, tables de démarrage pour 8 Go) — `src/conventions.h:15-18`. Noyau à `0xFFFFFFF004000000` + 48 Mo (`conventions.h:15-16`). Journal de panique = dernier Mo de la fenêtre (`conventions.h:32-38`, motif : la RAM réservée au payload se comporte en mémoire Device sous l'hyperviseur Qualcomm).
5. **Chargement Mach-O**, chained fixups (`src/xnu.h:35-68`), **signature PAC des pointeurs** si noyau arm64e (`src/pac.c:1-16` : clés aléatoires par boot, écrites dans une section de 80 octets du noyau).
6. **boot_args** (`src/xnu.h:17-33`) : `commandLine[1024]`, identique au `boot.h` patché — le chargeur **refuse de lancer** si la ligne dépasse (`src/run.c:362-373`). Le chargeur ajoute lui-même `lowdma_mb=`, `cpus=1` par défaut (`run.c:314-319`), `rd=md0` (`:321-329`), `hv_wdt_pet=1`, `ufs_shared_pa=`, `battery_shared_pa=` (`:330-357`).
7. **Device tree Apple écrit de zéro** (pas de patch d'un DT existant) — `src/run.c:380-700` ; voir §4.
8. **Saut** : caches nettoyés (dont descripteurs UEFI, car « dirty data-cache lines do not survive the MMU-off round trip » sous l'hyperviseur, `run.c` ~l.709-730), puis `jump_to_kernel(entry, ba_pa)`. Option `bootcpu=N` : noyau lancé **sur un autre cœur** via PSCI pendant que le cœur 0 garde l'USB et lit le journal en direct (`run.c:735`, `src/othercore*.c`, commit `d6d94ce0`).
9. **Côté noyau** : `hakios_board()` lit `/chosen/darwin-board` (`drivers/board/board.c:41-42`) et trouve sa ligne dans `board_table.h` généré ; carte inconnue ⇒ aucune feature (`board.c:128`). `bsd_init()` appelle `hakios_drivers_init()` une fois (`drivers/board/drivers.c` en-tête).
10. **SMP** : `psci_smp.c` (CPU_ON vers `LowResetVectorBase`, SMC ou HVC selon `/chosen/psci-method`, nettoyage de cache avant CPU_ON car le nouveau cœur lit la mémoire sans MMU ; arrêt des autres cœurs avant retour au chargeur) — `arch/arm64/kernel/psci_smp.c:1-30`.
11. **Retour au chargeur** : le chargeur **n'appelle jamais `ExitBootServices`** (déclaré `efi.h:67`, aucun appel dans `arch/arm64/boot/`), publie l'adresse d'un stub ; le noyau y revient avec msgbuf + panic + kprintf (`arch/arm64/kernel/loader_return.c:1-13`), le chargeur l'écrit dans la partition `logdump` et reprend la boucle USB.

---

## 4. Device tree et boot-args

### Format des descriptions matérielles (données, pas code)
- Deux fichiers par appareil, **syntaxe DTS** (sous-ensemble strict, lu par `tools/boardfile.py`, pas compilé par dtc) : `board.dts` (ce que le téléphone a : `features`, `backlight{}`, `buttons{}`, `touch{}`, `loader{}`, `uefi{}`, `boot{}`…) et `soc.dtsi` (où sont les blocs : `platform{}`, `clocks{}`, `display{}`, `spmi{}`, `rpmh{}`, `cpufreq{}`…) — `arch/arm64/boot/dts/README.md:3-10,12-55`.
- `tools/boards.py gen` produit **trois tables jamais commitées** : `board_table.h` (noyau), `platforms.h` (chargeur), `user_boards.h` (bibliothèques injectées) — `Documentation/architecture.md` (« Device data »).
- `tools/boards.py new NAME --soc SOC --dts phone.dts` amorce les deux fichiers **depuis le DTS Android** du téléphone (`tools/devicetree.py:from_dts()`) ; `compare` les confronte plus tard ; `status` dit quelle section manque à chaque feature ; `check` valide (`arch/arm64/boot/dts/README.md`, « What is made of them »).
- Procédure « ajouter une donnée » en 7 étapes : champ de `struct hakios_board` → schéma `tools/boards.py` → `table_text()` → template → `from_dts()` → pilote qui **loggue l'absence** au lieu d'un repli sur une valeur d'un téléphone → tests (`arch/arm64/boot/dts/README.md`, « Adding a kind of data »).
- Exemple `platform{}` (SM4350) : `psci`, `gic-dist`, `gic-redist`, `ufs`, `cores`, `core-shift`, `small-cores` (`arch/arm64/boot/dts/redmi-note-10-je/soc.dtsi:86-97`) ⇒ `struct platform` du chargeur (`arch/arm64/boot/src/platform.h:5-31`).

### Device tree Apple remis à XNU (`arch/arm64/boot/src/run.c`)
- Racine : propriétés copiées de l'**identité d'un vrai iPhone** extraite de son `DeviceTree.bin` de l'IPSW (`mkidentity.py` → `identity.h`, ou blob dans le payload, `src/identity_given.c`) : `platform-name` (`run.c:408-409`), `/product`, `/haptics`, `/camera`.
- Ajouts fixes : `serial-number`, `mlb-serial-number`, `model-number "MQAC2"`, `regulatory-model-number "A1865"` (`run.c:411-415`), `chip-id 0x8015`, `board-id 0x06` (`run.c:462-463`), propriétés de sécurité (`secure-boot`, `certificate-*`, `effective-*`, `run.c:469-482`), `firmware-version "iBoot-8422.100.650"` (`:468`).
- `/chosen` : `random-seed`, `dram-base/size`, `display-scale/size/rotation`, `psci-method`, **`darwin-board`** (`:440`), `hakios,secondary-entry`, `boot-epoch`, ECID/MAC Wi-Fi/BT/hash manifeste dérivés d'une **graine `identity=`** (`src/unit.c`, `tools/identity.py`), NVRAM (`nvram-proxy-data`), `memory-map` avec `RAMDisk`/`RAMDisk1` (`:500-515`), `machine-timeouts/global-scale` (`:518-520`).
- `/defaults` (`kern.vm_compressor=2`, `serial-device`), `/buttons`, `/options`, `/pram`.
- `/cpus` : un nœud par cœur, `reg`=MPIDR, `small-core` + `cluster-type 'E'`/`'P'` pour l'AMP (`:621-646`) ⇒ ordonnanceur Edge avec `__ARM_AMP__` (`arch/arm64/include/pexpert/BCM2837.h:19`, commit `17101b57`).
- `/arm-io` : `device_type`=nom de carte, `ranges` = fenêtre I/O unique (`io-base/io-size`), `gic` (`arm,gic-v3`), `uart0` (`arm,pl011`) si présent, `isp` pour MobileGestalt (`:648-680`).

### Boot-args
- **319 boot-args** documentés, page **générée** depuis les commentaires `name=` du code (`Documentation/boot-args.md:3-6`, `tools/bootargs.py`, `make docs` ; `make docs-check` en CI).
- Règle : un pilote matériel ne fait rien sans son boot-arg **et** sans sa feature dans `board.dts` (`CONTRIBUTING.md`, « Rules that keep the project portable »).
- Pilotes en **étapes numérotées** : `adreno=N` exécute 1..N, `adreno_only=K`, `adreno_skip=mask`, `adreno_return=1` (retour au chargeur) — `Documentation/boot-args.md` section `adreno.c`. Même schéma pour `ft5x06_steps=N`, `bt=-1/1/2`, `sensors=1/2`, `touchscreen=-1/1` : **-1 = lire seulement, 1 = identifier, 2 = service complet**.
- Composition à l'exécution : boot-args du `board.dts` `boot{}` → defconfig (`BENCH_DEFCONFIG`) → `BENCH_CMDLINE` (`bench:28-35`).

---

## 5. Patchs noyau par thème

7 patchs, 99 fichiers Apple touchés (`grep -c "^diff --git"` : 19/28/6/13/4/18/11) ; plus ~206 fichiers ajoutés via l'overlay (`overlay_files | wc -l`). Table : `kernel/patches/series`. Résumé : `kernel/patches/README.md`.

| Thème | Patch | Contenu (source : `kernel/patches/README.md`) |
|---|---|---|
| **Build** | `0001-build` | Build Linux/clang + cctools ou ld64.lld ; `config/MASTER` + `conf/files` ; machine BCM2837 ; `XNU_PTRAUTH_DATA_PTRS_PLAIN` (`0001-build.patch:286`) ; firehose/pthread liés depuis le SDK ; objets externes (`HAKIOS_OBJECTS`) |
| **Plateforme arm64 / boot** | `0002-platform-arm64` | Protocole de boot du chargeur (boot.h 1024 o, graine d'entropie 64 o), checkpoints, retour au chargeur au lieu de l'extinction ; garde `HAS_STD_PAC` (`0002-platform-arm64.patch:163`) ; PAC ARMv8.3 standard si présent ; PSCI ; GICv3 (`pe_fiq.c`) ; kpc vide ; tables pour 8 Go, DMA hors fenêtre non-cacheable, pas de `DC ZVA` sur mémoire Device (`:372`) ; console copiée vers le journal du chargeur ; **timebase 24 MHz** émulée (`tb24`, `:929`, commit `d059dc21`) |
| **IOKit** | `0003-iokit` | Jamais de veille (avant `8637bd1a`), `IOMedia` no-op, `/dev/md1`, UUID plateforme après crypto, `regtrace=1` |
| **Mach / ordonnancement / IPC / panics** | `0004-mach` | `sched_slow_secondaries`, work-interval CoreAudio, `ipc_legacy=1`, filtre de messages sandbox, pas de trust cache/Image4 (AMFI/Sandbox stand-ins), panics et `brk` vers le journal du chargeur, aucun kext chargé (`OSKext.cpp`) |
| **VM** | `0005-vm` | Shared region 7 Gio (cache dyld Darwin 27), pager dyld et slide appliquent les fixups arm64e **sans signer**, cryptex dans Preboot |
| **Processus / signature / AMFI** | `0006-bsd-process` | Binaires arm64e acceptés sur CPU arm64 ; **`kern.exec_inject`** (injection de bibliothèques par nom de programme) ; `exec_swap=NAME:PATH` ; privilèges répondus par AMFI ; pression mémoire calculée sur la RAM réelle ; `rd=md0` masqué de `kern.bootargs` ; `lockdown_mode_state_public` ; `posix_spawnattr` Darwin 27 ; diagnostics `systrace=`, `trace_sysctl=1` |
| **FS** | `0007-vfs` | Root sur RAM disk ≥ 4 Go (`memdev.c`), `apfs`/`ramfs` enregistrés, `ATTR_CMN_FULLPATH` (sinon aucune app enregistrée sous Darwin 27), bind-mount PID 1, `/private/var` déclaré « apfs » à fileproviderd, `trace_open=`, `trace_attr=` |

Code ajouté par thème (overlay) :
- **Signature / AMFI / Sandbox** : `security/amfi/miniamfi.c:1-13` (table AMFI maison, trust cache vide, aucune politique), `miniamfi_entitlements.cpp:1-10` (entitlements lus dans la signature du binaire, non vérifiés), `kernel/overlay/bsd/kern/kern_minimac.c:1-23` (tout binaire ad hoc = platform binary ; Sandbox répond « autorisé » partout, sauf conteneur et BlastDoor).
- **arm64e sans PAC** : `arch/arm64/tools/pacstrip.c` (réécriture 1:1 du cache dyld et des Mach-O, re-hash des pages de signature, `:1-30`) + `arch/arm64/kernel/a64emu.c:1-24` (émulation à l'EL0 de RETAA/BRAA/BLRAA/PAC*/AUT*/PACGA→EOR/LDRAA/LDAPUR/STLUR/FJCVTZS/SB) + `darwin/tools/fips26.py` (recalcule le HMAC FIPS de corecrypto après pacstrip : `fips26.py:4-7`).
- **PAC standard (v8.3+)** : `arch/arm64/kernel/pac_std_asm.h:1-25` (clés EL0/EL1 partagées → bascule dans locore, clés processus dérivées de `jop_pid`/`rop_pid`) + `arch/arm64/boot/src/pac.c`.
- **SMP** : `psci_smp.c`, `gic_v3_irq.c`, `cpu_idle.c`.
- **FS** : `fs/apfs/` (lecture/écriture, libdeflate/libzbitmap), `fs/ramfs/`.

---

## 6. Abstraction plateforme / SoC

- **Trois couches** (`Documentation/architecture.md`, « Three layers ») : *données d'appareil* (board.dts/soc.dtsi, aucun code), *pilotes de composants* (`drivers/board/`), *le portage* (`kernel/patches/`, chargeur, `darwin/`). Objectif : un nouveau téléphone = seulement la couche données.
- **Un seul noyau pour toutes les cartes** ; la carte est découverte au boot via `/chosen/darwin-board` (`build.config.arm64:1-3`, `drivers/board/board.c:28-47`).
- **Features en bitmask** `HAKIOS_HAS_*` (`drivers/board/board.h:34-70`) ; un pilote teste `hakios_board_has()` après son boot-arg et **imprime la ligne manquante** sinon (`CONTRIBUTING.md`).
- **Aucun nom de téléphone dans le code** : renommage `redwood_*` → `hakios_*` (`CHANGELOG.md:631-639`).
- **Distinction des générations de blocs par registre de version, jamais par nom de puce** (arbitre SPMI v5/v7/v8, PON, EPSS vs OSM) — `Documentation/chipsets.md:5-8,55-70`. Bloc inconnu ⇒ dit et laissé tranquille.
- **Six téléphones factices** dans `workbench/devices/` (dont des « puces inventées » avec composants sur d'autres broches/bus) pour attraper toute valeur codée en dur (`Documentation/architecture.md`, « Device data »).
- **Résolution d'adresses** :
  - Noyau : aucune adresse de symbole résolue ; les clés PAC sont dans une **section dédiée** « so that no symbols are needed to find it » (`src/pac.c:14-15`).
  - Espace utilisateur : adresses de méthodes SpringBoard **par build iOS** dans une table `case $BUILD` (`23G90`, `24B119`) puis `sed` dans le source (`darwin/userland/inj26.sh:18-38`) ; chaque hook **vérifie l'adresse attendue** et s'abstient sinon. Build inconnu ⇒ hooks désactivés avec un message (`inj26.sh:33`). Pas de recherche par motif d'octets.
  - Injection : `kern.exec_inject` + bibliothèques qui contrôlent la méthode remplacée (`Documentation/architecture.md`, « Darwin user space »).
- **Nouveau SoC** : fragment Kconfig `bringup` (pilotes communs seuls) + defconfig `phone_first` (1 cœur, GPU off, tout à 0) — `Documentation/chipsets.md:9-11`, `arch/arm64/configs/phone_first_defconfig`.

---

## 7. Debug, journaux, outils

| Outil | Rôle | Réf. |
|---|---|---|
| `loader_return.c` | Retour du noyau au chargeur (panic, fin, `loader_return_after=S`) avec msgbuf + panic buffer + kprintf ; pas de port série nécessaire | `arch/arm64/kernel/loader_return.c:1-13`, `boot-args.md:629-636` |
| `logdump` | Journal chargeur + noyau écrit dans une partition dédiée, uniquement si elle existe et si le journal tient ; relu après flush | `arch/arm64/boot/src/logstore.c`, `arch/arm64/boot/README.md` (« What it writes ») |
| Récupération USB fastboot | Le chargeur reste résident, reçoit noyau/images, `bench log`, `screenshot`, `recording`, `sound`, `memmap`, `selftest`, `hang` (test watchdog) | `bench:5-24`, `src/usb.c`, `src/commands.c` |
| Noyau sur un autre cœur | `bootcpu=N` : journal lu en direct pendant le run (`BENCH_FOLLOW=10` s) | `run.c:735`, `build.config.bench` |
| Checkpoints | `bench run [N]` s'arrête au checkpoint N ; `CHECKPOINT_SELFTEST 999` teste seulement le chemin de retour | `bench:9`, `src/conventions.h:29` |
| `tools/logcheck.py` | Lit un journal **pilote par pilote** (préfixe `adreno:`, `bt-uart:`) : ok / STOPPED / disabled ; `--against OLD NEW` = régressions, code retour 1 | `tools/logcheck.py:1-17` |
| `make ready` / `make day` | Vérifie avant de brancher le téléphone ; journée de runs enchaînés avec résumé dans `logs/day-*/` | `Makefile:23-24` |
| Diagnostics noyau | `systrace=`, `trace_sysctl=1`, `trace_open=`, `trace_attr=`, `regtrace=1`, `user_exception_trace` limité (10/10 s), `hakios_prof=NAME` (profileur échantillonné) | `kernel/patches/README.md`, `drivers/board/drivers.c:95` |
| QEMU | `make qemu` : boot comme un téléphone (UEFI réel), shell, tests ; `qemu_smp_test.sh` sur 4 cœurs | `Makefile:176-179`, `build.config.qemu` |
| `fakekernel` | Faux noyau hôte (proc_find, etc.) pour compiler les pilotes tels quels | `workbench/fakekernel/` |
| `tools/check-publishable.sh` | Refuse firmware, fichiers Apple, DT vendeur, chemins `/home/NOM` | `NOTICE.md` (« Excluded ») |

---

## 8. Avancées récentes datées

Activité : 208 commits en octobre (à partir du 27), **2216 en novembre**, 21 en décembre (au 03). Pic 11–18 novembre (275 à 400 commits/jour). Auteurs : shimoku74 (1954), vcvkk (454), hxfuxyy (19), wannq (14), asahi0416 (3). Plusieurs messages portent `Co-Authored-By: Claude Opus 5.5` (ex. `d6d94ce0`). **Un seul tag** : `v0.1.0` (`4ab189db`, 2026-10-22), sur aucune branche distante. CHANGELOG sans versions, sections « Unreleased » (`CHANGELOG.md:3-7`).

### Avant le 2026-11-06 (contexte)
| Date | Commit | Avancée |
|---|---|---|
| 2026-10-12 | `f12b3694` (main) | XNU + iOS 16.5 sur POCO X5 Pro (redwood) et QEMU |
| 2026-10-27 | `62f74c69` | Début de `common` (Metal étape 1) |
| 2026-10-30 | `5990102e` | Darwin 26 sur SM7350 sans PAC : pacstrip, census, build arm64 xnu-12377, émulateur EL0 |
| 2026-10-31 | `fa733338`, `afbd6e04` | Darwin 26 puis 27.2 jusqu'au home screen sur Renoir |

### Depuis le 2026-11-06 (mis en avant)
| Date | Commit | Avancée |
|---|---|---|
| 2026-11-10 | `f2cce861` | Release Renoir XNU 12377 « RAM-only » |
| **2026-11-11** | **`b3b7e375`** | **Restructuration : un patch de 75 000 lignes + 25 patchs empilés → `UPSTREAM` + overlay (126 fichiers) + 7 patchs thématiques (89 fichiers Apple)** |
| 2026-11-11 | `d6d94ce0` | Chargeur : noyau sur un autre cœur d'un CPU sans PAC (corrige un fault sur registres de clés inexistants) |
| 2026-11-11 | `ecb2e7ad`, `3fd37744` | Redwood : iOS 27.2 jusqu'au lock screen ; window server iOS 27 dessiné par l'Adreno (HakiosMetalCA) |
| 2026-11-12 | `574a4faa` | `boards.py new` écrit board.dts et soc.dtsi |
| 2026-11-13 | `5472bb39`, `3c32b48c` | Clés PAC seulement s'il y en a ; un volume de données restauré démarre iOS 27 |
| 2026-11-14 | `cd4a850b` | Test QEMU SMP à 4 cœurs (puis verrous, pipes, mmap…) |
| 2026-11-15 | `56f537d1`, `7525fb8c` | Shaders QuartzCore/RenderBox de Darwin 27 via ir3 |
| 2026-11-16 | `bf16891a` | Defconfigs (jeux de boot-args par run) |
| 2026-11-17 | `abc19fb9`, `96f852b3` | Kconfig façon Linux + fragments |
| 2026-11-17 | `64f33063`, `b58eb44d` | Une image unique par téléphone ; pilote UFS natif du noyau (`phone_perf`) |
| 2026-11-18/19 | `d69daa10`, `c1b05450`, `4c697dcc` … | Vague de durcissement + tests hôtes (a64emu vs CPU réel sous qemu-aarch64, psci_smp, fuite de clé IA dans le journal…) |
| 2026-11-20 | `5f66acc5` | Build noyau natif macOS |
| 2026-11-20 | `56864597`, `d0da0dfb` | Arbitre PMIC v7 (SM8450+) et lecture du DTS multi-bus |
| 2026-11-21 | `7b791312`, `d102b13e`, `958c7733` | Chargeur reste en récupération USB sans payload ; console EFI U-Boot Redwood ; transport USB partagé |
| 2026-11-22 | `62e09f85` | Bring-up Darwin préparé pour un dépôt chargeur compagnon (−3349 lignes) |
| **2026-11-29** | **`17101b57`** | **Noyau compilé ARMv8.2 + ordonnanceur Edge sur cœurs asymétriques (motif d'après le message : sans Edge, 46 i/s sur 7 cœurs contre 69 sur les 4 A78 seuls)** |
| **2026-11-29** | **`d059dc21`** | **Timebase 24 MHz d'iPhone émulée sur compteur 19,2 MHz (×5/4, CNTKCTL_EL1 pour piéger les lectures EL0) ; `tb24=0` pour désactiver** |
| 2026-11-29 | `c580699d` | Ligne de boot 1024 octets alignée sur `boot.h` (paniques aléatoires et MAC Wi-Fi tronquée sinon) ; scanout par adresse |
| 2026-11-29 | `32f64f9a`, `e069a56c`, `c094016b`, `f1263059` | `/private/var` en APFS sur la flash ; Bluetooth WCN6750 ; capteurs via le hub DSP ; GNSS |
| 2026-11-30 | `67441619` | Fusion du travail redwood/iOS 27 dans `common` (197 fichiers, +41 510) |
| 2026-11-30 | `2f499c11` (opencore) | `tools/opencore.sh` : tout Snapdragon via OpenDuet, sans portage UEFI par téléphone |
| 2026-12-02 | `9ea8984c`…`0ebf04e4` | Paquet Redmi Note 10 JE (SM4350), contributeur externe |
| 2026-12-03 | `aae6e8b9`, `cfca0a34`, **`8637bd1a`** | IOReportHub ; XTRA GNSS ; **veille système (`syssleep=1`)** |

---

## 9. Réutilisable pour Exynos 9820 / Galaxy S10 ? Licences

| Élément | Réutilisable ? | Pourquoi | Licence |
|---|---|---|---|
| Méthode `UPSTREAM` + overlay + patchs thématiques + `series` + `export.sh`/`verify.sh` (`kernel/lib.sh`, `kernel/*.sh`) | **Oui, directement** — même commit XNU `ac9718fb` | Indépendant du SoC | APSL-2.0 |
| `pacstrip.c`, `a64emu.c`, `fips26.py` | **Oui** si le 9820 n'a pas PAuth (à confirmer, cf. questions) ; nous avons déjà notre propre chemin arm64e (mémoire « arm64e 0218 ») → à comparer, pas à remplacer à l'aveugle | Visent explicitement les cœurs ARMv8.2 sans PAC | APSL-2.0 (pacstrip dans `arch/arm64/tools/` : non listé explicitement dans `NOTICE.md`, voir questions) |
| Timebase 24 MHz (`d059dc21`) | **Idée oui**, rapport à adapter à la fréquence du compteur du 9820 | iOS suppose 24 MHz en dur | APSL-2.0 (patch 0002) |
| Edge/AMP (`__ARM_AMP__`, `cluster-type`, `XNU_CPU_FLAGS`) | **Oui** : le 9820 a 3 grappes (M4/A75/A55) — à décrire en E/P | Indépendant du SoC | APSL-2.0 / MIT pour la config |
| `psci_smp.c` | **Probablement** si S-Boot/Mu exposent PSCI (à vérifier) | Générique ARM | APSL-2.0 |
| `gic_v3_irq.c` | **À vérifier** : HakiOS n'a pas de pilote GICv2 (`build.config.qemu:16`) | Dépend du GIC du 9820 | APSL-2.0 |
| AMFI/Sandbox stand-ins (`miniamfi.c`, `kern_minimac.c`) | **Oui, comme référence** | Indépendants du SoC | APSL-2.0 |
| `fs/apfs/` (lecture/écriture), `fs/ramfs/` | **Oui** si on veut quitter HFS (nos patchs 0002/0003 sont HFS) | Indépendant | APSL-2.0 (+ libdeflate MIT, libzbitmap GPL-2.0+ OR MIT pris sous MIT, `NOTICE.md:19-22`) |
| Format board.dts/soc.dtsi + `tools/boards.py`/`boardfile.py`/`devicetree.py` | **Le format et l'outillage oui**, le schéma non (clés Qualcomm : SPMI, RPMh, TSENS, EPSS…) | Il faudrait un schéma Exynos (PMU, CMU, S2MPS, ACPM…) | MIT |
| `tools/bootargs.py`, `tools/logcheck.py`, `tools/kconfig.py`, `scripts/tests-for.py`, `MAINTAINERS` | **Oui** (outillage) | Indépendants | MIT |
| Chargeur `arch/arm64/boot/` | **Partiellement** : structure en parties, DT écrit de zéro, identité depuis l'IPSW, retour au chargeur, logdump, USB fastboot. Spécifique Qualcomm : watchdog hyperviseur, `uefi-charger`, UFS/DSU, `PAYLOAD_BASE 0xF0000000` | Notre XnuLoader est un équivalent ; à comparer | APSL-2.0 |
| `drivers/board/*` (Adreno, SPMI, RPMh, GLINK, QMI, WCN, TSENS, EPSS, GENI…) | **Non** | 100 % Qualcomm (`Documentation/chipsets.md:1-4`) | APSL-2.0 |
| `drivers/iokit/Mini*.cpp` (IOSurface, IOMobileFramebuffer, AppleKeyStore, IOReport, IOHIDResource, FairPlay) | **Oui en grande partie** (côté IOKit générique), à adapter au framebuffer DECON | Remplaçants de kexts Apple | APSL-2.0 |
| `components/metal` (Adreno/freedreno/ir3) | **Non pour le GPU**, oui pour le front-end AIR→NIR | Mali-G76 ≠ Adreno | MIT pour `components/metal/plugin/` et fichiers SPDX ; reste APSL (`NOTICE.md:12-14`) |
| Branche `mtk` : `redwood_mali.c`, `RedwoodMali.cpp`, panfrost + AIR | **Le plus proche de notre GPU** (Mali-G52, Bifrost, sur XNU 8796) | À croiser avec notre `B2LMaliService` | Pas de `LICENSES/` vu dans la liste des fichiers de la branche (voir questions) |
| `darwin/userland/inj26.sh` + `inject_*.c` | **Méthode oui** (table par build + vérification) | Indépendant | APSL-2.0 |

---

## 10. Qualité : tests, CI, conventions

- **CI** : un seul workflow `.github/workflows/check.yml` (ubuntu-24.04, 20 min max) : `make check`, `kernel/verify.sh`, `kernel/syntax-check.sh`. Le noyau n'est **pas** lié en CI (chaîne Darwin requise) (`check.yml:1-9`).
- **Tests** : ~120 fichiers dans `workbench/` ; pilotes compilés **sans modification** contre des modèles du matériel (`spmi_model.h`, `tlmm_model.h`, `i2c_device_model.h`…), sous ASan/UBSan sur l'hôte et aussi en aarch64 sous `qemu-aarch64` ; chargeur testé en vrai sous QEMU+UEFI (`workbench/README.md:1-30`) ; mutation testing (`workbench/mutants.py`, `mutate.sh`).
- **`MAINTAINERS`** à la Linux (F:/T:/D:/K:), vérifié par `workbench/maintainers_test.py` ; `scripts/tests-for.py FICHIER` ou `make changed` = tests à lancer pour un changement (`MAINTAINERS:1-10`).
- **Conventions** : un sujet par commit, préfixe = ce qui est touché (`drivers/board/thermal:`, `Metal:`), corps = pourquoi (`README.md`, « How do I submit changes ») ; off par défaut, lecture avant écriture ; aucune valeur d'appareil dans le code générique ; `.clang-format`, `.editorconfig`, shellcheck dans `tools/lint.sh`.
- **Doc générée et vérifiée** : `boot-args.md` (`make docs-check`), `features.md` (`tools/boards.py features`), template qui doit expliquer chaque clé du schéma.
- **Doc pour IA** : **aucun** `AGENTS.md`/`CLAUDE.md`/`.cursor` (`git ls-files | grep -i "agents\|claude\|copilot\|cursor"` vide), bien que des commits soient co-signés par Claude.
- **Point d'entrée unique** : `Makefile` (make, pas just) ; `bench` pour le téléphone.
- **Publication** : `tools/check-publishable.sh` dans `make lint` ; release reproductible (`build.config.release`, `gzip -n`).

---

## 11. Bonnes pratiques à reprendre pour notre port (chemins exacts)

1. **Overlay + patchs par thème + aller-retour vérifié** — copier la logique de `references/hakios-xnu-kernel/kernel/lib.sh` (`OVERLAY_PLACES`, `series`, `patch_for`, `assembled_tree`), `kernel/assemble.sh`, `kernel/export.sh`, `kernel/verify.sh`. Chez nous : `beyond2lte-ios-refactor/patches/` (74 patchs numérotés par build) + `xnu-overlay/` (contient des fichiers `*.before-0296` etc.) → regrouper en ~7 thèmes avec une table `patches/series`, et faire de `verify` un test.
2. **`kernel/UPSTREAM`** : même pin `ac9718fb` — un fichier unique de 3 lignes, et `assemble` refuse tout autre commit.
3. **Une seule ligne de boot partagée** : vérifier que la taille de `commandLine` de notre XnuLoader (`beyond2lte-ios-refactor/uefi/XnuLoader`) égale celle du `boot.h` patché, et ajouter un test qui compare les deux (comme `workbench/tools_test.py`, cf. `arch/arm64/boot/src/xnu.h:9-17`) ; refuser de booter si la ligne est tronquée (`run.c:362-373`).
4. **Décrire le S10 en données** : un `board.dts`/`soc.dtsi` (format `arch/arm64/boot/dts/README.md`) + un générateur de tables pour noyau/chargeur/injecteurs, au lieu de constantes dans les pilotes `B2L*`. Le schéma est à écrire pour Exynos.
5. **Boot-args documentés par le code** : commentaire `name=` à côté de la lecture + générateur à la `tools/bootargs.py` → `docs/boot-args.md` vérifié en CI.
6. **Defconfigs** : jeux de boot-args nommés par type de run (`arch/arm64/configs/phone_first_defconfig` : 1 cœur, GPU off, tout à 0) à brancher sur notre `b1l-tools/b1l-build.sh`.
7. **Pilotes en étapes numérotées** `drv=N`, `drv_only=K`, `drv=-1` (lecture seule) — cf. `adreno=` dans `Documentation/boot-args.md`.
8. **`logcheck` pilote par pilote** (`tools/logcheck.py`) avec `--against` pour détecter les régressions entre deux builds, branché sur nos journaux USB (`b2l-usb.py`).
9. **Timebase 24 MHz** (`d059dc21`) et **Edge/AMP** (`17101b57`, `arch/arm64/include/pexpert/BCM2837.h:19`, `kernel/env.sh:43`, `cluster-type` dans `/cpus`) : deux gains mesurés sur leur matériel.
10. **Retour au chargeur sans ExitBootServices + logdump** (`arch/arm64/kernel/loader_return.c`, `arch/arm64/boot/src/logstore.c`) : à comparer avec notre chaîne de journaux actuelle (USB série).
11. **Tests hôtes des pilotes** contre des modèles (`workbench/fakekernel/`, `workbench/*_model.h`) + `MAINTAINERS`/`tests-for.py` : priorité aux parties à logique (parsing, files d'attente, carte mémoire du chargeur : `workbench/loader_window_test.c`).
12. **Hooks utilisateurs par build iOS avec vérification** (`darwin/userland/inj26.sh:18-38`) plutôt que des adresses fixes non contrôlées.
13. **`check-publishable`** (`tools/check-publishable.sh`) avant toute publication vers `ios-b1lte`.
14. **Pin unique de toutes les dépendances** (`components/upstream.dts` + `tools/components.py check`).

---

## 12. Questions ouvertes

1. **Branche `devices`** : citée partout (`arch/arm64/boot/dts/README.md`, `Documentation/architecture.md`) mais absente de `git ls-remote` (6 têtes seulement). Les paquets Renoir/Redwood ne sont donc pas consultables ici.
2. **Identité incohérente ?** Le DT racine reprend l'identité d'un iPhone de l'IPSW (README : fichiers d'iPhone12,1), mais `run.c:413-415,462-463` écrit en dur `MQAC2`, `A1865`, `chip-id 0x8015`, `board-id 0x06` (références qui correspondent, à ma connaissance, à l'iPhone X / T8015 — non vérifié dans le dépôt). Impact réel inconnu.
3. **Commentaire obsolète** : `arch/arm64/boot/loader.c:10` dit « exits boot services », alors qu'aucun appel à `exit_boot_services` n'existe et que `loader_return.c:4-6` dit l'inverse.
4. **Redmi Note 10 JE** : son README revendique home screen, Metal matériel, Wi-Fi, BT, caméra… (`arch/arm64/boot/dts/redmi-note-10-je/README.md:8-21`) mais son `board.dts` ne liste que `cpufreq-epss` et `buttons-pmic` ; les pilotes cités (NT36672C, WCN3988, Adreno 619) ne sont pas dans `common`. Probablement dans le dépôt externe du contributeur.
5. **Exynos 9820** : PAuth absent ? GIC v2 (GIC-400) ou v3 ? Fréquence de `CNTFRQ` (pour le ratio vers 24 MHz) ? PSCI disponible sous S-Boot/Mu ? — à vérifier sur notre matériel / nos journaux, HakiOS ne dit rien de ce SoC.
6. **Licence de la branche `mtk`** (pilote Mali) : pas de dossier `LICENSES/` visible dans la liste des fichiers de la branche ; le `NOTICE.md` de `common` mentionne le portage MediaTek seulement comme source d'idées Bluetooth. À vérifier avant toute reprise de code.
7. **`arch/arm64/tools/pacstrip.c`** : non cité nommément dans `NOTICE.md` (qui liste `arch/arm64/kernel/`, `arch/arm64/include/`, `arch/arm64/configs/xnu/`, `arch/arm64/boot/`) ; licence par défaut incertaine (APSL comme `userland/` d'origine ou MIT comme `tools/` ?).
8. **Veille système** (`8637bd1a`, `syssleep=1`) : seul le début du message a été lu ; mécanisme exact (PSCI SYSTEM_SUSPEND ? WFI ?) non étudié.
9. **Rythme de commits** (jusqu'à 400/jour, co-signatures Claude) : la doc est très abondante, mais certaines affirmations des README (« seen on a phone » vs « not run on a phone ») sont à prendre fonction par fonction, le dépôt le dit lui-même (`README.md:31-33`).
