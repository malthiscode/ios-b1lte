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
- Phase 2 terminée, plus :
  - build macOS à froid OK (10 min, `out/kernel-macos-ref`) ; noyau iOS identique après les constantes SoC (`tools/kernel-same.py`) ;
  - tests : 81 passent, 3 sautés (pas de qemu, pas de `out/research-0073`), 0 échec (`tests/run.py`) ;
  - loader UEFI depuis `boot/xnuloader/` : identique octet par octet à celui de `mu-work-b1l-touch` (avant le nettoyage).
- Phase 3 commencée (rien n'a été écrit sur le téléphone) :
  - `docs/boot-args.md` généré et vérifié par un test ; test de taille des lignes de commande ;
  - loader : BootSurvey retiré, repli `\EFI\B2L\kernel` + `seed.bin` retiré, `b2l_pacga_siphash` retiré.
    Flashé avec l'accord du propriétaire (B1L-0473 = 0472 avec seulement ce loader) : iOS démarre jusqu'à l'interface.
    macOS n'a pas été testé avec ce loader.

- Phase 3, suite : `tools/logcheck.py` (état de chaque pilote à partir d'un journal, `--against`) et `docs/logs.md`.
  Le loader prend ses adresses PMU et pinctrl dans `b2l_soc.h` (binaire identique). Tests : 82 OK, 3 sautés, 0 échec.

- Phase 3 : adresses du framebuffer nommées une fois ; set Metal dans `gpu/kernel/b2l_metal_set.h` (un seul endroit
  à changer, test `test-metal-set.py`). Noyau iOS identique (kernel-same). Le noyau macOS n'a pas été reconstruit pour ces
  deux changements. Tests : 83 OK.
- Phase 3 restante, avec un test sur le téléphone : identité de carte (`B2L_BOARD=beyond1lte` change la DTB ajoutée).

## Prochaines étapes
- Avec l'accord du propriétaire : démarrer macOS avec le loader 0473.
- Phase 3 suite : device tree (une seule source pour le DT du loader), gestion d'erreurs du loader, questions ouvertes de la
  section Phase 3. À regarder aussi : environ 70 processus ouvrent le GPU par minute (relances en boucle ?).
