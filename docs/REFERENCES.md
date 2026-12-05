# Dépôts de référence

Ils sont clonés hors du projet, en lecture seule, dans `~/Developer/s10-port/references/` (`git clone --filter=blob:none`).
Aucun des deux n'a de wiki (`.wiki.git` introuvable le 2026-12-04).

| Rôle | Dépôt | Commit étudié | Licence |
|---|---|---|---|
| REF_KERNEL | https://github.com/oosexgang/hakios-xnu-kernel | `e72c3edd` (2026-12-03), 2445 commits | APSL-2.0 pour ce qui modifie xnu et pour `userland/` ; MIT pour `tools/`, `workbench/`, les DTS et la doc ; les fichiers tiers gardent la leur (voir son `NOTICE.md`) |
| REF_METAL | https://github.com/oosexgang/hakios-metal | `d36f329` (2026-11-05), 352 commits | MIT ; les valeurs Adreno viennent de Mesa (MIT) |

Note : le dernier commit de hakios-metal indique que le pilote est désormais développé dans le dépôt du noyau
(`components/metal/plugin/`). L'état de l'art Metal se lit donc aussi dans REF_KERNEL.

## Compatibilité
- Notre code noyau modifie xnu : il est sous APSL-2.0, comme REF_KERNEL. On peut reprendre leur code APSL en gardant les en-têtes.
- Le code MIT (hakios-metal, outils) se reprend avec sa notice (`gpu/metal/LICENSE.hakios-metal` existe déjà).
- Le dépôt du port n'a pas de fichier LICENSE à la racine (voir `OPEN_QUESTIONS.md`).

## Ce qui a été repris
(rempli au fil des phases 3 et 4 : fichier, commit d'origine, licence)

| Notre fichier | Repris de | Comment | Licence |
|---|---|---|---|
| `tools/srctree.py` | REF_KERNEL `kernel/lib.sh`, `assemble.sh`, `export.sh` | méthode (amont + overlay + patchs par thème, aller-retour vérifié), réécrite en Python | MIT |
| `tools/bootargs.py`, `docs/boot-args.md` | REF_KERNEL `tools/bootargs.py` | idée d'une page générée et vérifiée par un test, réécrite | MIT |
| `tools/logcheck.py` | REF_KERNEL `tools/logcheck.py` (`e72c3edd`) | structure (états ok/STOPPED/disabled/said, `--against`) ; table des pilotes refaite pour les nôtres | MIT |
