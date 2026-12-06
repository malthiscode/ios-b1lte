# tools/host — outils côté PC (ex `~/Developer/s10-port/b1l-tools`)

Importés tels quels le 2026-12-04, sans les copies `.before-*` ni les binaires construits (`.ipa`, `nc-static`).
Changements à l'import :
- le numéro de série du téléphone et le chemin d'`adb` viennent de `B2L_SERIAL` et `ADB` (voir `config/local.env.example`) ;
- `b1l-build.sh` construit le dépôt qui le contient, et non plus `~/Developer/s10-port/beyond2lte-ios`.

Ces scripts écrivent sur le téléphone (`flash-*`, `system-add-*`, `install-*`, `set-*`) : ne jamais les lancer sans
l'accord du propriétaire. Leur fusion et leur nettoyage sont le chantier 8 du plan (`docs/analysis/REFACTOR_PLAN.md`).
Ils pointent encore vers des données de `~/Developer/s10-port/` (`progress/`, `build-metal/`, `mu-work-b1l-touch/`,
`beyond2lte-ios/out/live/`).
