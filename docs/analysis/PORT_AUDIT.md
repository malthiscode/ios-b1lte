# Audit du port — synthèse

État étudié : commit `a4909ec` (instantané du 2026-12-04, builds jusqu'à B1L-0472) et `xnu/` réel.
Détails et preuves (fichier:ligne) :
- [PORT_AUDIT_boot_kernel.md](PORT_AUDIT_boot_kernel.md) : démarrage, noyau, pilotes, patches, build, tests, docs.
- [PORT_AUDIT_gpu_tools.md](PORT_AUDIT_gpu_tools.md) : pile GPU (Metal, GLES, CPU) et outillage PC.

## Ce qu'est le port aujourd'hui

```mermaid
flowchart LR
  SBoot[S-Boot Samsung] --> Shim[BootShim] --> Mu[Mu UEFI<br/>mu-work-b1l-touch, hors dépôt]
  Mu --> Loader[XnuLoader<br/>uefi/XnuLoader] --> XNU[XNU ac9718fb<br/>+ patches + overlay]
  XNU --> launchd --> SB[SpringBoard / backboardd]
  Loader -. second noyau .-> macOS[XNU cible macOS<br/>WindowServer plante]
  SB --> Metal[libhakiosmetal scion<br/>AIR→NIR→Bifrost via Mesa] --> Mali[HakiosMali / B2LMetalAccel<br/>Mali-G76]
```

Le même `boot.img` porte deux noyaux, iOS et macOS, et macOS démarre par défaut depuis B1L-0395. iOS atteint
SpringBoard avec les apps, le Wi-Fi, l'audio, la batterie, la luminosité et le Bluetooth (la liste des appareils
s'affiche, la connexion d'écouteurs reste à corriger). Le GPU affiche 17,6 i/s sur la calculatrice et 9,6 i/s sur
les pages en verre.

## Où vit la source (le problème n° 1)

| Partie | Dans le dépôt ? | Où est la vraie version | Sauvegarde phase 0/1 |
|---|---|---|---|
| Pilotes et fichiers noyau ajoutés | en partie (`xnu-overlay/`) | `xnu/` (ignoré) : 7 fichiers n'existent que là, 11 y sont plus récents | `backups/xnu-*-2026-12-04.*` |
| Modifs de fichiers Apple du noyau | en partie (`patches/`, dont 2 invalides) | `xnu/` : 14 fichiers sans patch, 19 avec des hunks en plus | idem |
| Traducteur AIR et patches Mesa | en partie (`userspace/mesa/air-b2l/apply.py`) | `build-mesa/mesa-25.0.7/` : B1L-0422, 0459 et 0463 n'existent que là et seraient effacés au prochain build Mesa | `backups/mesa-25.0.7-local-2026-12-04.diff` |
| Firmware UEFI (Mu) | non | `mu-work-b1l-touch` : 34 modifications non commitées | `backups/mu-work-b1l-touch-*-2026-12-04.*` |
| Build, flash, logs | non (`b1l-tools/`) | `~/Developer/s10-port/b1l-tools`, qui construit l'original et non le worktree | `backups/b1l-tools-2026-12-04.tgz` |
| Notes de build 0374..0472 | non | `~/Port iOS 26 to S10/docs/` (374 fichiers) | (pas de sauvegarde ; dossier non modifié) |
| Recette du noyau macOS | nulle part | lue a posteriori dans `compile_commands.json` | — |

## Les 12 problèmes à traiter en premier

1. **Source non reproductible.** Voir le tableau ci-dessus. Aucun clone frais ne redonne le noyau, le Mesa ou le firmware flashés.
2. **Build iOS cassé** : `XNU_TARGET_OS_OSX` est utilisé comme valeur C dans `mach_loader.c:1766,1828`.
3. **`prepare-xnu.sh` cassé** : conflit sur `IOUserClient.cpp`, patches 0100..0113 non appliqués, 0104 et 0107 invalides, patch 0056 annulé par `perl`.
4. **Pilote GPU sans isolation** : un seul espace d'adresses pour tous les processus, n'importe qui peut ouvrir HakiosMali, importer une IOSurface par son ID ou soumettre un job. S'y ajoutent une course pouvant mener à un use-after-free (`free()` sans verrou), un TOCTOU dans SUBMIT et un verrou global tenu pendant les attentes GPU.
5. **Données personnelles** dans Git : la photo du propriétaire (dans le dépôt et intégrée au payload SpringBoard) et deux numéros de série de téléphone.
6. **Mauvaise identité de carte** : la DTB et le manifeste sont ceux du S10+ (SM-G975F), et le DT du loader se déclare `samsung,beyond2lte`.
7. **Valeurs matérielles dispersées** : PMU `0x15860000` défini 6 fois, PERI0 et ALIVE 4 à 5 fois. La ligne de commande du noyau est codée dans le loader et contient des options mortes.
8. **Le nom du set Metal est codé à environ 9 endroits** (v169, et un reste v88), en plus de la règle « ne jamais remplacer un fichier publié ».
9. **Fichiers fourre-tout** : `B2LCPU.cpp` gère SMP, DVFS, RTC, thermique et la première mise en route du GPU, et inclut l'audio, la batterie et l'USB écrits dans des `.h`. Le Mali est mis en route deux fois, le gouverneur DVFS GPU ne tourne jamais et la fréquence rapportée (26 MHz) est fausse.
10. **Le noyau modifie la racine** à chaque démarrage, injecte `DYLD_INSERT_LIBRARIES` selon le nom du processus, et contient 37 tests sur des noms de processus. Le test Metal tourne aussi à chaque boot dans weatherd.
11. **Hygiène** : 246 copies `.before-*` suivies par Git, 38 tests sur 83 obsolètes, chemins `/opt/homebrew` et `/Users/orhuntx`, warnings masqués par `-w`, doc à la build 0100 sur le S10+.
12. **Outillage** : pas de point d'entrée unique ni de `--help`, série adb et partitions en dur, scripts en double (system-add, watch, usb-log, hash), dépendances non épinglées (ref-scion, mamba, KDK, Mu).

Les questions ouvertes de ces audits sont reprises dans [../OPEN_QUESTIONS.md](../OPEN_QUESTIONS.md).
