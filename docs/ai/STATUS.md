# État du refactor (branche `refactor/clean-architecture`)

Mis à jour : 2026-12-04, fin de la phase 0.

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

## En cours
- Phase 0 terminée. Phase 1 (analyse) pas commencée.

## Prochaines étapes
- Phase 1 : `docs/analysis/` (PORT_AUDIT, REF_KERNEL_STUDY, REF_METAL_STUDY, GAP_ANALYSIS, REFACTOR_PLAN), puis validation du propriétaire.
