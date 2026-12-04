# Journal des sessions du refactor

## 2026-12-04 — Phase 0 (sauvegarde, copie, baseline)

- Port : `~/Developer/s10-port/beyond2lte-ios`, branche `b1l` (`3a558d6`), avec 349 changements non commités (B1L-0374..0472).
  Sur accord du propriétaire, ils sont capturés sans toucher au working tree, avec un index temporaire, dans le commit `a4909ec`
  (branche `snapshot/pre-refactor-2026-12-04`, tag annoté `backup/pre-refactor-2026-12-04`).
- Bundle : `~/Developer/s10-port/backups/beyond2lte-ios-backup-2026-12-04.bundle` (60 Mo, `git bundle verify` OK,
  sha256 `f9f5f7b9…2502`).
- Trouvé : la source réelle du noyau n'est pas entièrement dans le dépôt (11 fichiers plus récents dans `xnu/`, ignoré).
  Sauvegarde dans `backups/xnu-worktree-2026-12-04.diff` (291 Ko) et `backups/xnu-untracked-2026-12-04.tgz` (5,5 Mo).
  Vérifié : un checkout neuf de `ac9718fb` plus ces deux fichiers donne exactement le `xnu/` d'origine (`diff -rq` vide).
- `b1l-tools/` (non versionné) est sauvegardé dans `backups/b1l-tools-2026-12-04.tgz`.
- Worktree : `~/Developer/s10-port/beyond2lte-ios-refactor`, branche `refactor/clean-architecture`. Son `xnu/` est un clone neuf
  (`--depth 1`) d'Apple xnu avec la copie de l'état d'origine par-dessus.
- Références clonées dans `~/Developer/s10-port/references/` (voir `docs/REFERENCES.md`).
- Baseline : voir `docs/perf/BASELINE.md`. Le build complet iOS de la source actuelle échoue (`XNU_TARGET_OS_OSX` dans
  `mach_loader.c`, travail macOS du 29 novembre).
