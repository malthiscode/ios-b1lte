# Baseline (avant tout changement) — 2026-12-04

Source : commit `a4909ec` (snapshot de `b1l` + travail non commité) et `xnu/` identique à l'original.
Machine : i7-7500U (2 cœurs / 4 fils), 12 Go, macOS 26, KDK 26.5 (25F71).

## Build

| Mesure | Valeur | Source |
|---|---|---|
| Build noyau iOS complet, à froid (`build-kernel.sh`, 4 jobs, `-w`) | **échec à 343 s** (845 s user, 223 Mo RSS max) : `mach_loader.c:1766,1828` utilise `XNU_TARGET_OS_OSX` dans une expression C, ce qui casse la cible iOS | `out/baseline-kernel-full.{log,time}` du worktree |
| Build noyau incrémental (étape `kernel` de `b1l-build.sh`) | 30 à 155 s, médiane ≈ 45 s sur les 16 derniers builds | `~/Developer/s10-port/progress/*.status` |
| Paquet `boot.img` (étape `package`) | 2 à 6 s, médiane 3 s | idem |
| Écriture SYSTEM (blocs changés) | 54 à 110 s, médiane ≈ 65 s | idem |
| Écriture BOOT | 2 à 3 s | idem |
| Recette du noyau macOS | non enregistrée : `PLATFORM=MacOSX`, cible `arm64-apple-macosx26.5.0`, lue dans `compile_commands.json` de `out/xnu-macos-0421` | — |
| Warnings du compilateur | **inconnus** : la production compile avec `CWARNFLAGS=-w CXXWARNFLAGS=-w` | `b1l-build.sh` |
| Préparer xnu depuis un checkout neuf (`prepare-xnu.sh`) | **échec** : « Refusing to replace a different local overlay file: `iokit/Kernel/IOUserClient.cpp` » après les 59 patches | — |

## Tailles (dernier paquet flashé, B1L-0472)

| Binaire | Octets |
|---|---|
| `boot.img` | 50 044 912 (sur 57 671 680 disponibles) |
| noyau iOS dans le paquet | 22 460 808 |
| noyau macOS dans le paquet | 23 008 624 |
| UEFI (`uefi-kernel.bin`) | 4 570 494 |

Le `manifest.json` du paquet indique `"model": "SM-G975F"` (S10+). Le téléphone est un SM-G973F (beyond1lte) : l'étiquette est héritée de beyond2lte.

## Tests (sans téléphone)

83 scripts dans `tests/` (`.py` et `.sh`, hors copies `.before-*`).

| Lancement | OK | Échec |
|---|---|---|
| Sans argument | 27 | 56 |
| Les échecs relancés avec `xnu` (et `xnu-overlay`) en argument | +18 | 38 |
| **Total** | **45** | **38** |

Causes des 38 échecs : des tests qui ne suivent plus le code (membres renommés ou supprimés : `recoveries`, `planeCount`,
`fScaled`, `button`…), des fichiers cherchés au mauvais chemin (`kern_exec.c`, `mach_port.c`…), un module Python
absent (`b2l_board`), des fonctions non déclarées hors noyau (`proc_getpid`). Il n'y a pas de lanceur unique : chaque test
attend ses propres arguments. Détail : `out/baseline-tests*.tsv` et `out/test*-*.log` du worktree.

## Démarrage

Pas mesuré dans cette phase, car il faut le téléphone. État connu d'après les builds : iOS démarre jusqu'à SpringBoard
avec les apps, le Wi-Fi, l'audio et le Bluetooth (liste). macOS est l'OS par défaut depuis 0395, avec une connexion
automatique (0461-0462), puis WindowServer plante.
Procédure proposée : journal noyau par USB (`b1l-tools/b2l-usb.py`), en mesurant le temps entre la ligne du XnuLoader
et le premier `SpringBoard` (à faire avec l'accord du propriétaire).

## GPU (mesures existantes, B1L-0385, `~/Port iOS 26 to S10/docs/ui-perf.md`)

| Scène | Images affichées/s | Passes de rendu/image |
|---|---|---|
| Calculatrice (verre) | 17,6 | ~195 |
| Pages en verre | 9,6 | ~320 |
| Coût d'une passe | ~230 µs de GPU à 650 MHz | — |

Le CADisplayLink de l'app annonce 52 à 60 i/s, mais le noyau compte les images vraiment affichées (`B2L PROF: swaps`).
La mémoire GPU et les p50/p95 ne sont pas mesurés.

## Code

| Zone | Fichiers | Lignes |
|---|---|---|
| `xnu-overlay/` (dont `iokit` 43 403, `bsd` 32 278, `libkern` 17 389, `osfmk` 3 731) | 170 | 97 063 |
| `patches/` (73 patches) | 73 | 8 510 |
| `userspace/` (dont `metal` 24 919, `mesa` 12 008) | 37 | 38 365 |
| `uefi/` | 36 | 2 820 |
| `scripts/` + `tools/` | 52 | 4 392 |
| `tests/` | 126 | 10 608 |
| `docs/` (dans le dépôt) | 198 | 11 680 |

Les lignes excluent les copies et les payloads générés (`*_payload.h`, `MenuIcons.h`).

- Fichiers suivis : 949, dont **244 copies de sauvegarde** (`*.before-NNNN`, `*bak`).
- TODO/FIXME/HACK/XXX : 0.
- Doublons exacts : `b2l_ram_ranges.h` (dans `platform/s10/memory` et `xnu-overlay/pexpert`), `beyond1lte-8g-dt.json` =
  `beyond2lte-8g-dt.json`, et les deux licences hakios-metal.
- Hors dépôt : `b1l-tools/` (≈ 60 scripts, non versionné), 374 docs dans `~/Port iOS 26 to S10/docs/`, et
  11 fichiers noyau modifiés seulement dans `xnu/`.
