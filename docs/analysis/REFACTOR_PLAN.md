# Plan du refactor

Base : [PORT_AUDIT.md](PORT_AUDIT.md) et [GAP_ANALYSIS.md](GAP_ANALYSIS.md). Règle commune : build vert et tests hôtes verts à la fin de
chaque chantier. Rien n'est écrit sur le téléphone sans accord. Les `git mv` vont dans des commits séparés.

## 1. Décisions à prendre par le propriétaire

| # | Question | Options | Recommandation |
|---|---|---|---|
| D1 | Où vit le code noyau à nous (pilotes `B2L*`, `b2l_*`, GPU) ? | **A.** `kernel/overlay/` miroir des chemins xnu (tout au même endroit, simple). **B.** Rangé par sujet (`drivers/`, `gpu/kernel/`, `platform/s10/`) + une table `kernel/places` qui dit où chaque fichier va dans xnu (c'est ce que fait REF_KERNEL pour son propre code, `kernel/lib.sh`) | **B** : c'est l'arborescence voulue par le brief et la méthode de la référence. Coût : `assemble`/`export` doivent lire la table |
| D2 | Renommer `b2l`/`beyond2lte` en `b1l`/`s10` dans le code ? | Renommer tout (≈ 100 000 lignes) / garder les identifiants et corriger seulement l'identité de la carte | **Garder** les identifiants (risque sans gain, expliqué dans `GLOSSARY.md`). Corriger le manifeste et la DTB ; le `compatible` du DT seulement après un essai sur le téléphone |
| D3 | Données personnelles (photo, numéros de série) | Les sortir de l'arbre (`config/local/`, ignoré ; payload SpringBoard généré au build) / les garder | **Sortir** de l'arbre. L'historique les garde : on ne le réécrit pas, et cette branche ne doit jamais être poussée telle quelle (publication via `ios-b1lte` + vérification automatique) |
| D4 | Firmware Mu | Série de patches Mu dans `boot/firmware/` + Mu épinglé / fork Mu séparé | **Patches** dans le dépôt (une seule source) |
| D5 | Licence du dépôt | APSL-2.0 (noyau) + MIT (outils, doc), comme la référence / autre | **APSL-2.0 + MIT**, avec `LICENSES/` et `NOTICE.md`. À trancher : `B2LWifi.cpp` reprend la structure de `bcmdhd` (GPL), et scion était MIT à `a6f4bc38` mais `userland/` est APSL à HEAD |
| D6 | Double démarrage macOS | Dans le périmètre (deux cibles noyau) / en pause | **Dans le périmètre** : `make kernel-ios` et `make kernel-macos` |
| D7 | Architecture GPU | Garder la génération 1 (Gallium/panfrost) et la nettoyer / passer à la génération 2 de la référence (cœur C++ qui écrit le flux de commandes) | **Génération 1 nettoyée** dans ce refactor, avec une couche Transport (ABI noyau) isolée. La génération 2 sera un chantier à part, décidé sur mesures |

## 2. Arborescence cible (avec D1 = B)

```
/
├── README.md  AGENTS.md  CLAUDE.md  CHANGELOG.md  NOTICE.md  Makefile
├── LICENSES/                 # APSL-2.0, MIT, textes tiers
├── config/
│   ├── s10.mk                # une seule source : appareil, partitions, set Metal, versions épinglées
│   ├── local.example         # chemins de la machine, série adb (copié en config/local, ignoré)
│   └── bootargs/             # « defconfigs » : jeux de boot-args nommés (ios, macos, safe, gpu-off…)
├── boot/
│   ├── xnuloader/            # ex-uefi/XnuLoader
│   ├── firmware/             # patches Mu + script de build du FD (ex-prepare-boot-firmware, build-boot-firmware)
│   └── package/              # boot.img : ex-scripts/package-boot.py, b2l_board.py
├── kernel/
│   ├── UPSTREAM              # ac9718fb, épinglé
│   ├── places                # table « fichier du dépôt → chemin dans xnu »
│   ├── patches/              # séries thématiques (signature-amfi, sandbox, arm64e, hfs, smp, diag, macos…) + series
│   ├── overlay/              # fichiers ajoutés à xnu qui ne sont pas des pilotes (config MASTER, conf/files…)
│   └── *.sh                  # assemble / export / verify
├── platform/s10/             # constantes matérielles nommées (PMU, PERI, ALIVE, RAM, IRQ), DT, SMP, DVFS, ACPM
├── drivers/                  # un dossier par pilote : display, touch-hid, ufs, usb, wifi, bluetooth, audio, battery, …
├── gpu/
│   ├── kernel/               # HakiosMali, B2LMetalAccel, B2LSurface, B2LFramebuffer (via kernel/places)
│   ├── metal/                # ex-userspace/metal (plug-in, scion)
│   ├── mesa/                 # patches Mesa versionnés + Mesa épinglé (fini apply.py par remplacements)
│   └── gles/                 # voie EAGL/GLES
├── userland/                 # dylibs injectées, outils iOS (springboard, bluetool, bootstrap)
├── tools/                    # côté PC : build, flash, logs, logcheck, doctor (ex-b1l-tools + scripts)
├── tests/                    # host/ (unitaires), gpu/, tools/ ; un lanceur unique
├── third_party/              # BearSSL, HFS, libpthread épinglés (aujourd'hui stage-*.py)
└── docs/                     # cf. phase 7 du brief ; journal/builds/ pour les notes build-NNNN
```

## 3. Correspondance ancien → nouveau (résumé ; le détail fichier par fichier ira dans `docs/MIGRATION.md`)

| Ancien | Nouveau |
|---|---|
| `uefi/XnuLoader/` | `boot/xnuloader/` |
| `uefi/BootSurvey/` | supprimé (jamais embarqué) |
| `scripts/package-boot.py`, `b2l_board.py`, `prepare-boot-firmware.py`, `build-boot-firmware.sh` | `boot/package/`, `boot/firmware/` |
| `patches/0001..0113` | `kernel/patches/<thème>/` + `kernel/patches/series` (régénérés par `export`) |
| `xnu-overlay/iokit/Kernel/arm/B2L{CPU,PlatformExpert,ACPM}*`, `osfmk/arm64/b2l_*`, `pexpert/…/B2L.h` | `platform/s10/` |
| `xnu-overlay/…/B2L{Wifi,Bluetooth,Audio,Battery,Input,Usb,…}`, `bsd/dev/b2l_ufs*`, `redwood_dwc3.c`, `hid/` | `drivers/<pilote>/` |
| `xnu-overlay/…/B2LMetalAccel*`, `B2LSurface*`, `B2LFramebuffer*`, `B2LMaliService*`, `b2l_mali*` | `gpu/kernel/` |
| `xnu-overlay/bsd/kern/b2l_{amfi,sandbox,…}.c`, compat arm64e | `kernel/overlay/` (pas des pilotes) |
| Fichiers Apple complets dans l'overlay (`IOUserClient.cpp`…) | patches dans `kernel/patches/` |
| Fichiers qui n'existaient que dans `xnu/` (7) et modifs directes (33) | rapatriés à leur place ci-dessus |
| `common/memory`, `common/smp`, `common/cache` | `platform/s10/` (doublon `b2l_ram_ranges.h` supprimé) |
| `userspace/metal/`, `userspace/mesa/` | `gpu/metal/`, `gpu/mesa/` |
| `userspace/b2l_eagl_app.m`, `b2l_accel_gles.c`, `graphics-compat.m` | `gpu/gles/` |
| `userspace/b2l-springboard.m`, `b2l-bluetool.c`, `system-app-bootstrap.*`, `hfs-install-compat.m` | `userland/` |
| `userspace/wallpaper/` | `config/local/` (ignoré, D3) |
| `scripts/*` (build, stage, test-*.sh), `tools/*` | `tools/` et `tests/` |
| `~/Developer/s10-port/b1l-tools/*` (hors dépôt) | `tools/` (fusionnés, cf. audit GPU §7.3) |
| `docs/build-NNNN.md`, `docs/NNNN-*.md` | `docs/journal/builds/` |
| `~/Port iOS 26 to S10/docs/*.md` (hors dépôt) | `docs/journal/` et docs thématiques (textes seulement, sans les images) |
| `*.before-*`, `*bak`, `*.orig`, `*.0312-async`… (246) | supprimés |

## 4. Chantiers, dans l'ordre

Chaque chantier a ses critères de réussite, tous vérifiables sans le téléphone, sauf ceux marqués 📱 (accord nécessaire).

1. **Rapatrier toute la source** (P0). On importe dans le dépôt l'arbre `xnu/` réel, le diff Mesa, les modifs Mu et `b1l-tools`.
   ✔ Depuis un clone frais, l'assemblage redonne un `xnu/` identique (`diff -r` vide), de même pour l'arbre Mesa et les sources Mu.
2. **Hygiène** (P1). On supprime les 246 copies, on sort les données personnelles (D3) et on ajoute les licences (D5).
   ✔ 0 fichier `.before-*` ; un script de vérification ne trouve ni série, ni photo, ni chemin `/Users/` ou `/opt/homebrew`.
3. **Méthode noyau** (P0). On écrit `kernel/UPSTREAM`, `assemble`, `export` et `verify`, puis on régénère les patches par thème.
   ✔ `make verify-kernel` : assemble → export → assemble donne un arbre identique ; 0104, 0107 et 0056 sont corrigés, `perl` est supprimé.
4. **Build iOS et macOS** (P0). On corrige `mach_loader.c` et on écrit la recette macOS dans le Makefile.
   ✔ `make kernel-ios` et `make kernel-macos` passent à froid. Les noyaux ne diffèrent de 0472 que par la correction (comparaison des symboles).
   📱 Démarrage iOS et macOS au moins aussi loin qu'en 0472.
5. **Restructuration** (P1). On fait les `git mv` du §3 (commits purs), puis on corrige les chemins (D1).
   ✔ Les noyaux produits sont identiques octet pour octet au chantier 4, hors date de build.
6. **Configuration unique** (P1). On crée `config/s10.mk`, `config/local.example` et le set Metal généré (`b2l_metal_set.h`).
   ✔ Plus aucun nom de set, aucune série, aucune partition en dur (vérifié par `grep`).
7. **Constantes matérielles** (P1). Les adresses SoC sont nommées une seule fois dans `platform/s10/`, et la ligne de commande vient des defconfigs.
   ✔ Chaque adresse n'est définie qu'une fois ; les noyaux restent identiques (les valeurs ne changent pas).
8. **Outillage** (P1). On crée le `Makefile` (`setup build clean test bench flash logs debug doctor`) et on fusionne les scripts.
   ✔ Clone frais + `docs/BUILD.md` : `make setup && make build` réussit ; `make flash` refuse d'écrire sans confirmation.
9. **Tests** (P1). On crée un lanceur unique, on répare ou supprime les 38 tests cassés (en notant la raison) et on ajoute des tests ABI et MMU du GPU.
   ✔ `make test` est vert et termine en moins de 5 minutes.
10. **Pilote GPU, robustesse** (P1). On corrige l'UAF, le TOCTOU et le verrou tenu pendant les attentes, on retire 0x7c et 0x7f, on borne les tailles et on fait une seule mise en route du Mali.
    ✔ Les tests hôtes de l'ABI couvrent chaque sélecteur.
    📱 Les icônes et les apps Metal s'affichent comme en 0472.
11. **Identité de carte** (P1). On corrige le manifeste et `B2L_BOARD`.
    📱 Ensuite seulement, on teste le `compatible` du DT.
12. **Documentation** (P1). Phase 7 du brief.
13. **Performance** (P2, phases 4 et 6). On profile d'abord, puis on traite : IRQ job + `JS_HEAD_NEXT`, flush L2, cache de shaders sur disque, recyclage CPU. On ne garde que ce qui est mesuré meilleur.
14. **Plus tard** (P2) : description de la carte générée (`board.dts` Exynos), génération 2 du GPU, AS par processus, base de temps 24 MHz et AMP selon les mesures.

## 5. Risques

- **Le noyau « réel » n'a jamais été reconstruit depuis le dépôt.** Le chantier 1 compare l'arbre, pas le binaire.
  → On compare aussi les symboles et les tailles du noyau construit avec celui du paquet 0472.
- **Le changement du `compatible` du DT** peut casser des pilotes qui matchent la chaîne. → Chantier séparé, testé sur le téléphone.
- **Le flash.** La fusion des scripts pourrait perdre une garde (vérification de partition, relecture). → On garde les gardes existantes telles quelles, avec un test « à blanc » sans téléphone.
- **Une autre session** pourrait encore écrire dans `beyond2lte-ios` pendant le refactor. → On importe son état à la fin, ou on gèle l'original.
- **La licence de code repris** (bcmdhd, scion, branche `mtk`). → On réimplémente si c'est douteux, et on trace tout dans `REFERENCES.md`.
