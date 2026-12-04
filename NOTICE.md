# Licences et provenance

Décision D5 (`docs/adr/0001-decisions-refactor.md`). Les textes complets sont dans `LICENSES/`.

## Règle
1. **L'en-tête `SPDX-License-Identifier` d'un fichier fait foi.** La plupart des fichiers du port en ont déjà un
   (BSD-2-Clause pour l'essentiel, MIT, BSD-2-Clause-Patent côté UEFI) : ils gardent cette licence.
2. Sans en-tête :
   - code qui modifie ou étend xnu (`kernel/`, `xnu-overlay/`, patches noyau) : **APSL-2.0** ;
   - outils, scripts, tests et documentation : **MIT**.
3. Les patches gardent la licence du projet qu'ils modifient.

## Code tiers dans ce dépôt
| Chemin | Origine | Licence |
|---|---|---|
| `kernel/patches/`, `xnu-overlay/` (parties d'Apple) | Apple xnu `ac9718fb` (xnu-12377.121.6) | APSL-2.0 |
| `gpu/mesa/patches/`, `gpu/mesa/overlay/` | Mesa 25.0.7 | celle des fichiers Mesa modifiés (MIT pour l'essentiel) |
| `gpu/mesa/air/` | traducteur AIR→NIR « Darwin on redwood contributors » (Scion/HakiOS) | MIT (en-têtes) |
| `userspace/mesa/hakios-drm/` | HakiOS | à confirmer (aucun en-tête) |
| `userspace/metal/` (parties hakios-metal) | https://github.com/oosexgang/hakios-metal | MIT (`userspace/metal/LICENSE.hakios-metal`) |
| `boot/firmware/mu*/patches/` | Mu-Silicium, Mu_Basecore | BSD-2-Clause-Patent |
| images BMP de `boot/firmware/` | logo HakiOS | à confirmer |

## Points ouverts (voir `docs/OPEN_QUESTIONS.md`)
- `B2LWifi.cpp` reprend la structure de `bcmdhd` (GPL) : à vérifier avant toute publication.
- Licence de `hakios-drm` et du logo HakiOS.

## Jamais dans ce dépôt
Firmwares, IPSW, kernelcache, frameworks Apple, blobs Samsung, clés, numéros de série, photos privées.
Les entrées générées à partir de ces fichiers (payloads) sont exclues (`kernel/excludes`) et reconstruites localement.
