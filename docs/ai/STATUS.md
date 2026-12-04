# État du refactor (branche `refactor/clean-architecture`)

Mis à jour : 2026-12-04, fin de la phase 2.

## Ce qui marche
- Le point de départ est le commit `a4909ec` (branche `snapshot/pre-refactor-2026-12-04`, tag `backup/pre-refactor-2026-12-04`).
  C'est `b1l` à `3a558d6` plus tout le travail non commité des builds B1L-0374..0472.
- Le `xnu/` de ce worktree est une copie exacte du `xnu/` d'origine (le checkout `ac9718fb` plus 101 fichiers modifiés et 439 non suivis).
- Le build complet du noyau dans le worktree est mesuré dans `docs/perf/BASELINE.md`.

## Ce qui ne marche pas / pièges trouvés
- `scripts/prepare-xnu.sh` échoue sur un checkout neuf : l'overlay contient des copies complètes de fichiers d'Apple
  (`IOUserClient.cpp`…) et le garde « Refusing to replace » s'arrête, et les patches 0100..0113 ne sont pas appliqués.
  Le dépôt ne sait donc pas reconstruire seul la source du noyau flashé.
- 11 fichiers du noyau n'ont été modifiés que dans `xnu/`, qui est ignoré par Git, et sont plus récents que `xnu-overlay/`
  (`B2LPlatformExpert.cpp`, `b2l_sandbox.c`, `redwood_dwc3.c`…). Ils sont sauvegardés à part dans
  `~/Developer/s10-port/backups/xnu-*-2026-12-04.*`.
- L'outillage de build et de flash (`~/Developer/s10-port/b1l-tools/`) n'est pas versionné. Il est sauvegardé dans
  `backups/b1l-tools-2026-12-04.tgz`.
- 374 fichiers de suivi (`docs/ui-perf.md`, `metal-progress.md`…) vivent hors du dépôt, dans `~/Port iOS 26 to S10/docs/`.
- 244 copies de sauvegarde (`*.before-NNNN`, `*bak`) sont dans l'arbre.

- Modifs hors dépôt, aussi sauvegardées : Mesa (`build-mesa/`, dont B1L-0422/0459/0463 → `backups/mesa-25.0.7-local-2026-12-04.diff`),
  Mu (`mu-work-b1l-touch`, 34 modifs → `backups/mu-work-b1l-touch-*-2026-12-04.*`).

## En cours
- Phase 2 terminée (chantiers 1 à 5, plus le build iOS du chantier 4) :
  - `tools/srctree.py` reconstruit et vérifie les arbres noyau, Mesa, Mu et Mu_Basecore depuis le dépôt ;
  - Mesa 25.0.7 se construit depuis le dépôt, dylibs identiques octet par octet à celles de `build-mesa` ;
  - le noyau iOS se construit de nouveau (`mach_loader.c`, 6e86beb) ;
  - arborescence par thème (`kernel/`, `platform/s10/`, `drivers/`, `gpu/`, `boot/`, `userland/`), même arbre xnu ;
  - D3 et D5 appliquées (photo et séries hors de l'arbre, `LICENSES/` + `NOTICE.md`) ;
  - `tests/run.py` : 27 tests sur 83 passent, comme la baseline ; `scripts/test-*.sh` passent.
- Pas encore fait : build macOS de vérification (le changement de `mach_loader.c` garde sa logique), build à froid complet,
  recette dans un Makefile (chantier 8), 56 tests périmés (chantier 9).

## Prochaines étapes
- Phase 3 du brief. Côté plan : chantiers 6 (configuration unique : `tools/host` pointe encore vers
  `~/Developer/s10-port/…`, `build-gl.sh` vers ref-scion), 7 (constantes matérielles), 8 (Makefile), 9 (tests).
