# Brief Claude Code — Refactor complet du port iOS pour Samsung Galaxy S10

> **À remplir avant de lancer** (remplace les `<...>`)
>
> | Paramètre | Valeur |
> |---|---|
> | `MON_PORT` | `<chemin local ou URL de mon port iOS pour Galaxy S10>` |
> | `REF_KERNEL` | `<URL du repo de référence n°1 : noyau / chaîne de démarrage d'iOS>` |
> | `REF_METAL` | `<URL du repo de référence n°2 : accélération Metal native sur GPU non-Apple>` |
> | `VARIANTE_S10` | `<ex. SM-G973F = Exynos 9820 / Mali-G76 MP12 ; SM-G973U = Snapdragon 855 / Adreno 640>` (si vide : déduis-la du code et confirme-la-moi) |
> | `BRANCHE` | `refactor/clean-architecture` |
> | `DOSSIER_COPIE` | `../<nom-du-port>-refactor` |
> | `LANGUE_DOCS` | français (code, identifiants, commentaires de code et messages de commit en anglais) |

---

## 0. Ton rôle et la mission

Tu es un ingénieur système senior spécialisé en noyaux (XNU/Darwin, ARM64, Exynos/Snapdragon), en pilotes GPU et en Metal. Tu vas mener un **refactor complet** de mon port d'iOS sur Samsung Galaxy S10 (`MON_PORT`), en t'appuyant sur deux dépôts de référence :

1. **`REF_KERNEL`** : comment le noyau et la chaîne de démarrage sont construits pour démarrer iOS.
2. **`REF_METAL`** : comment l'accélération **Metal native** est implémentée sur un GPU qui n'est pas un GPU Apple.

**Important sur le GPU :** il ne s'agit **pas** d'un GPU distant ni de rendu déporté sur un autre appareil. L'objectif est qu'iOS utilise **le GPU intégré du S10 lui-même** (Mali-G76 sur Exynos 9820, ou Adreno 640 sur Snapdragon 855 selon `VARIANTE_S10`) avec une accélération Metal native : la pile Metal d'iOS doit s'exécuter sur ce GPU local.

Objectifs, par ordre de priorité :

1. **Que tout marche correctement** : le projet compile, démarre au moins aussi loin qu'avant, sans régression.
2. **Clarté et simplicité** : une structure de projet évidente, du code propre, sans doublons, sans code mort, sans « magie » non expliquée.
3. **Se rapprocher de l'état de l'art** des deux repos de référence (leurs avancées les plus récentes, pas seulement leur état d'il y a deux ans).
4. **Performance et efficacité** : démarrage plus rapide, GPU plus rapide, moins de ressources, gains **mesurés**.
5. **Refonte complète de la partie GPU / Metal** sur le GPU du S10.
6. **Outillage propre sur mon PC** : build, scripts, flash, debug, tout simplifié et fiable.
7. **Documentation complète**, pour les humains **et** pour toute future session d'IA (Claude Code ou autre), afin qu'elle comprenne immédiatement l'état du projet et son fonctionnement.

Réponds-moi en français. Lis ce brief en entier avant d'agir.

---

## 1. Règles non négociables

**Sauvegarde et Git**
- Ne modifie **jamais** la branche principale (`main`/`master`) ni le dossier d'origine. Tout le travail se fait dans `DOSSIER_COPIE`, sur `BRANCHE`.
- Si le working tree d'origine contient des modifications non commitées, **arrête-toi et signale-le-moi** avant de faire quoi que ce soit.
- Interdits : `git push --force`, réécriture d'historique de `main`, `git reset --hard` ou `git clean -fdx` dans le dossier d'origine, suppression de branches ou de tags existants.
- **Aucun `git push` sans mon accord explicite.**
- Commits petits et atomiques au format Conventional Commits (`refactor:`, `feat:`, `fix:`, `perf:`, `docs:`, `build:`, `test:`, `chore:`).
- Les **déplacements de fichiers** (`git mv`) se font dans des commits séparés **sans modification de contenu**, pour que Git suive l'historique.

**Téléphone**
- N'exécute **jamais** de commande qui écrit sur le S10 (Odin, Heimdall, `dd` vers des partitions, `adb` qui modifie le système ou le bootloader…) **sans mon accord explicite à chaque fois**. Prépare les commandes exactes et demande-moi.
- Privilégie les tests sans le téléphone (build, tests unitaires, émulateur s'il existe dans le projet).

**Licences et fichiers propriétaires**
- Identifie la licence de chaque dépôt (le mien et les deux références) **avant** de reprendre du code. Si les licences sont incompatibles, réimplémente l'idée au lieu de copier. Conserve les en-têtes et attributions, et trace la provenance dans `docs/REFERENCES.md`.
- Ne committe **jamais** de firmwares, IPSW, kernelcache, frameworks Apple, blobs Samsung, clés ou secrets. Ils doivent être ignorés par Git et obtenus par un script documenté.

**Méthode**
- **N'invente rien.** Chaque API, offset, registre ou comportement doit être vérifié dans le code source ou la doc. En cas de doute, note-le dans `docs/OPEN_QUESTIONS.md` et passe à autre chose plutôt que de deviner.
- **Pas de réécriture « big bang »** : refactor incrémental, build vert à la fin de chaque étape, comportement conservé sauf changement voulu (et documenté).
- **Aucune affirmation de gain sans mesure** : « plus rapide » doit toujours être justifié par un chiffre avant/après.
- Garde le langage et la toolchain existants, sauf raison forte documentée dans un ADR.

---

## 2. Organisation du travail

- Tiens une liste de tâches à jour tout au long du travail.
- Utilise des **sous-agents** (par exemple Explore) pour analyser les trois dépôts en parallèle et garder ton contexte principal propre.
- Dès la phase 0, copie ce brief tel quel dans `docs/ai/REFACTOR_BRIEF.md` sur la nouvelle branche. Relis-le après chaque compaction de contexte ou reprise de session.
- À la fin de **chaque phase** : mets à jour `docs/ai/STATUS.md` et `docs/ai/JOURNAL.md`, committe, puis donne-moi un rapport court (fait / mesuré / problèmes / suite).

---

## Phase 0 — Sauvegarde, copie, branche, mesures de référence

1. Vérifie l'état de `MON_PORT` (`git status`, branches, remote). S'il ne s'agit pas d'un dépôt Git, initialise-le et fais un commit de l'état actuel avant toute modification.
2. Sauvegarde :
   - tag `backup/pre-refactor-<AAAA-MM-JJ>` sur l'état actuel ;
   - copie indépendante complète : `git bundle create ../<nom-du-port>-backup-<date>.bundle --all`, puis vérifie-la avec `git bundle verify`.
3. Copie de travail : `git worktree add DOSSIER_COPIE -b BRANCHE`. Travaille **uniquement** là.
4. Le worktree ne contient pas les fichiers ignorés ou non suivis (firmwares, toolchains, configs locales). Liste-les, puis crée des liens symboliques ou documente comment les obtenir, **sans les committer**.
5. Clone les références **hors du projet**, en lecture seule, avec tout l'historique : `git clone --filter=blob:none <url> ../references/<nom>`. Clone aussi leur wiki s'il existe (`<url>.wiki.git`). Note le commit exact étudié.
6. **Baseline** (avant tout changement), consignée dans `docs/perf/BASELINE.md` :
   - temps de build complet et incrémental, warnings du compilateur, taille des binaires ;
   - jusqu'où le système démarre et en combien de temps (si mesurable sans flasher ; sinon, prépare la procédure et demande-moi) ;
   - GPU : FPS, temps de frame p50/p95, mémoire GPU, ou à défaut les benchmarks/tests existants ;
   - métriques de code : nombre de lignes par module, duplication, TODO/FIXME/hacks.

---

## Phase 1 — Analyse (lecture seule)

Produis ces livrables dans `docs/analysis/` :

1. **`PORT_AUDIT.md` — mon port.** Carte complète : arborescence, rôle de chaque dossier, chaîne de démarrage de la mise sous tension jusqu'au point le plus loin atteint, pilotes et périphériques du S10 (UART, interruptions, horloges, mémoire, stockage, écran, tactile, alimentation…), pile GPU actuelle, système de build, scripts et outils côté PC, documentation existante. Liste aussi les problèmes trouvés : code mort, doublons, valeurs magiques, adresses ou offsets codés en dur, gestion d'erreurs absente, incohérences entre la doc et le code, scripts cassés ou redondants.
2. **`REF_KERNEL_STUDY.md` — référence noyau.** Architecture de démarrage, préparation et chargement du noyau, device tree, boot-args, patchs appliqués, abstraction de la plateforme/SoC, outils de debug. Étudie **l'historique récent** (`git log`, tags, changelog, branches actives) et dresse la liste des avancées récentes.
3. **`REF_METAL_STUDY.md` — référence Metal.** Comment Metal est branché sur un GPU non-Apple : couche d'interception/implémentation de l'API, traduction des shaders (MSL / AIR / metallib vers le jeu d'instructions ou l'IR du GPU cible), gestion mémoire et ressources (buffers, textures, heaps), command buffers et soumission, synchronisation (fences, events), présentation à l'écran, interface avec le pilote noyau du GPU, caches de pipelines et de shaders. Ici aussi, liste les avancées récentes.
4. **`GAP_ANALYSIS.md`** : tableau `Sujet | Mon port | REF_KERNEL / REF_METAL | Écart | Action proposée | Priorité | Risque`.
5. **`REFACTOR_PLAN.md`** : la nouvelle arborescence cible, la correspondance `ancien chemin → nouveau chemin`, la liste ordonnée des chantiers avec des critères de réussite vérifiables, et les risques.

### ⏸ Point de validation

Présente-moi un résumé de l'audit et du plan, puis **attends mon feu vert** avant la phase 2.

---

## Phase 2 — Restructuration du projet

Arborescence cible **indicative**, à adapter à la réalité du code :

```
/
├── README.md            # quoi, état, démarrage rapide
├── CLAUDE.md            # contexte pour Claude Code (importe AGENTS.md)
├── AGENTS.md            # contexte commun à toutes les IA
├── CHANGELOG.md
├── Makefile / justfile  # point d'entrée UNIQUE : setup, build, test, flash, debug
├── boot/                # étages de démarrage, chargement du noyau
├── kernel/              # patchs, config et intégration du noyau
├── platform/s10/        # spécifique au SoC : device tree, carte mémoire, IRQ, horloges
├── drivers/             # pilotes et périphériques (hors GPU)
├── gpu/                 # pile Metal sur le GPU du S10 (voir phase 4)
├── tools/               # outils côté PC (build, flash, logs, extraction de firmware…)
├── config/              # configuration centralisée, une seule source de vérité
├── tests/               # tests unitaires, d'intégration, benchmarks
├── third_party/         # code externe vendoré, avec licences
└── docs/                # documentation (voir phase 6)
```

- Des commits `git mv` purs d'abord, puis la correction des chemins, includes et build.
- Toutes les valeurs propres au matériel (adresses, IRQ, horloges, tailles) sont centralisées et nommées : plus aucune valeur magique dispersée.
- Les noms de fichiers, fonctions et options suivent des conventions cohérentes, documentées dans `docs/CONVENTIONS.md`.

---

## Phase 3 — Noyau et chaîne de démarrage

- Aligne la chaîne de démarrage sur les bonnes pratiques et les avancées récentes de `REF_KERNEL`, en ne gardant que ce qui s'applique au S10.
- Remplace les adresses et offsets codés en dur par une résolution robuste (symboles, motifs, tables par version) si la référence le fait, pour supporter plus facilement de nouvelles versions d'iOS.
- Unifie la génération et le patch du device tree ainsi que la gestion des boot-args.
- Gestion d'erreurs explicite et journalisation unifiée (niveaux de log, console précoce) pour que chaque échec de démarrage soit diagnostiquable.
- Supprime le code mort et les expériences abandonnées : l'historique Git les conserve, et chaque suppression notable est notée dans le journal.
- Après chaque chantier : build, tests, puis vérification que le démarrage atteint au moins le même point qu'avant (sur le téléphone **uniquement avec mon accord**).

---

## Phase 4 — Refonte GPU : Metal natif sur le GPU du S10

Objectif : une pile Metal propre, rapide et maintenable qui s'exécute **directement sur le GPU du S10** (Mali-G76 / Adreno 640), en s'inspirant de `REF_METAL`.

1. **Cartographie de l'existant** : un appel Metal dans une app iOS → framework Metal → ma couche d'implémentation → compilation des shaders → pilote noyau du GPU → exécution sur le GPU → présentation à l'écran. Fais un diagramme de séquence Mermaid.
2. **Architecture cible en couches**, avec des interfaces claires et chacune documentée :
   - **API Metal** : objets `MTLDevice`, queues, command buffers, encoders, ressources ;
   - **compilation des shaders** : MSL/AIR → code du GPU cible, avec cache persistant ;
   - **gestion mémoire** : allocation, heaps, mapping CPU/GPU, mémoire unifiée, zéro copie quand c'est possible ;
   - **soumission et ordonnancement** des commandes ;
   - **synchronisation** : fences, events, attente CPU/GPU ;
   - **présentation** : affichage, vsync, rythme des frames ;
   - **interface noyau / pilote GPU** : ioctls ou équivalent, gestion des fautes GPU et reset ;
   - **mode dégradé** si une fonctionnalité n'est pas supportée : erreur claire ou rendu logiciel, jamais de crash silencieux.
3. **Tableau de couverture des fonctionnalités Metal** (`docs/gpu/FEATURE_MATRIX.md`) : supporté / partiel / absent, comparé à `REF_METAL`.
4. **Performance** (à garder seulement si c'est mesuré meilleur) : regroupement des soumissions, pipeline CPU/GPU asynchrone, cache de pipelines et de shaders, réutilisation des allocations, élimination des copies et des synchronisations inutiles, adaptation aux spécificités de l'architecture du GPU (par exemple le rendu par tuiles de Mali).
5. **Robustesse** : validation de tous les paramètres qui viennent de l'espace utilisateur vers le pilote (tailles, index, adresses), sans corruption mémoire possible.
6. **Tests** : tests unitaires de la traduction des shaders et de la gestion mémoire, tests de rendu de référence (comparaison d'images), benchmarks reproductibles avec un script unique.

---

## Phase 5 — Outillage côté PC

Je veux que tout fonctionne **simplement et correctement depuis mon PC** :

- **Un seul point d'entrée** (`make` ou `just`) avec des commandes claires : `setup`, `build`, `clean`, `test`, `bench`, `flash`, `logs`, `debug`, `doctor`.
- **`setup` / `doctor`** : vérifient et installent les dépendances et la toolchain avec les versions fixées, et diagnostiquent l'environnement (outils manquants, mauvaise version, téléphone détecté ou non).
- **Builds reproductibles** : versions de toolchain fixées, aucun chemin absolu propre à ma machine, configuration locale dans un fichier ignoré par Git avec un exemple fourni (`config/local.example`).
- **Scripts consolidés** : fusionne les scripts redondants, supprime ceux qui sont cassés, ajoute `set -euo pipefail` (ou l'équivalent), des messages d'erreur clairs et une aide `--help`.
- **Flash et récupération** : un script guidé, avec confirmation avant toute écriture sur le téléphone, et une procédure de retour à l'état de stock documentée.
- **Logs et debug** : récupération des logs de démarrage, symbolication, procédure de debug documentée.
- Ajoute un formatage et un lint automatiques (et, si pertinent, une CI qui build et teste).
- Le test final de cette phase : sur un clone frais, en suivant **uniquement** `docs/BUILD.md`, `setup` puis `build` réussissent.

---

## Phase 6 — Performance et efficacité globales

- Profile le démarrage, le pilote GPU et les chemins chauds. Optimise d'abord les vrais goulots d'étranglement.
- Compare chaque optimisation à la baseline de la phase 0. Garde-la seulement si le gain est réel, et consigne le résultat dans `docs/perf/RESULTS.md`.

---

## Phase 7 — Documentation pour les humains et pour les IA

La documentation doit refléter **le code réel** : chaque commande documentée doit avoir été exécutée. Pas de fiction, pas de doublons (une seule source de vérité, avec des liens vers elle).

**À la racine**
- `README.md` : ce qu'est le projet, son état actuel, matériel requis, démarrage rapide en cinq commandes maximum, liens vers la doc.
- `AGENTS.md` : le contexte pour toute IA. Il contient le résumé du projet, la carte du dépôt, les commandes essentielles, les règles (sécurité du téléphone, Git, licences, blobs), les pièges connus et où trouver quoi. Concis, idéalement moins de 150 lignes.
- `CLAUDE.md` : court. Il importe `@AGENTS.md`, puis ajoute les consignes propres à Claude Code, dont **le rituel de session** :
  - **au début** : lire `docs/ai/STATUS.md` et les dernières entrées de `docs/ai/JOURNAL.md` ;
  - **à la fin** : mettre à jour `STATUS.md`, ajouter une entrée datée au `JOURNAL.md`, et noter toute décision dans un ADR.
- `.claude/settings.json` : des règles `deny` pour les commandes dangereuses (écriture sur le téléphone, `git push --force`, etc.), afin que les sessions futures soient protégées par défaut.

**Dans `docs/`**
- `ARCHITECTURE.md` : vue d'ensemble avec diagrammes Mermaid.
- `BOOT_FLOW.md` : chaîne de démarrage étape par étape.
- `gpu/` : `OVERVIEW.md`, `SHADERS.md`, `MEMORY.md`, `FEATURE_MATRIX.md`.
- `BUILD.md`, `FLASHING.md` (avec la récupération), `DEBUGGING.md`, `TOOLS.md`.
- `HARDWARE_S10.md` : SoC, GPU, carte mémoire, périphériques, variantes du S10.
- `CONVENTIONS.md`, `GLOSSARY.md` (XNU, kernelcache, device tree, AIR, metallib, Mali/Bifrost…).
- `REFERENCES.md` : ce qui a été repris de chaque dépôt de référence, avec le commit exact et la licence.
- `MIGRATION.md` : la correspondance ancien chemin → nouveau chemin, pour que je retrouve mes fichiers.
- `adr/NNNN-titre.md` : une fiche par décision importante (contexte, décision, alternatives, conséquences).
- `ai/STATUS.md` (ce qui marche, ce qui ne marche pas, en cours, prochaines étapes), `ai/JOURNAL.md` (journal daté des sessions), `ai/REFACTOR_BRIEF.md` (ce brief).
- `OPEN_QUESTIONS.md`, et `perf/` (`BASELINE.md`, `RESULTS.md`).

**Dans chaque module principal**
- Un `README.md` court : rôle, fichiers clés, interfaces, pièges.

---

## Phase 8 — Vérification finale et rapport

**Checklist « terminé »**
- [ ] Sauvegarde (tag et bundle vérifié), branche et worktree créés ; dossier d'origine et `main` intacts.
- [ ] Build complet OK sur un clone frais en suivant uniquement la doc ; zéro nouveau warning.
- [ ] Tests OK, et de nouveaux tests ajoutés (GPU, mémoire, outils).
- [ ] Le démarrage atteint au moins le même point qu'avant (vérifié avec mon accord), ou bien l'écart est documenté.
- [ ] Tableau avant/après : build, démarrage, GPU, ressources, taille et complexité du code.
- [ ] Toute la documentation listée existe, ses liens fonctionnent et ses commandes ont été testées.
- [ ] Aucun blob propriétaire ni secret dans la branche.
- [ ] `STATUS.md` et `JOURNAL.md` sont à jour.

**Rapport final** (en français, dans `docs/ai/REFACTOR_REPORT.md` et résumé dans le chat)
- Résumé ; changements par zone (démarrage, noyau, GPU, outils, structure, docs).
- Tableau des mesures avant/après.
- Ce qui vient de chaque dépôt de référence.
- Régressions ou risques connus, questions ouvertes.
- Ordre de relecture conseillé des commits, et proposition de fusion (sans fusionner ni pousser toi-même).

---

## Si tu es bloqué

- Accès impossible à un dépôt ou outil manquant : dis-le-moi clairement et continue sur le reste.
- Une action nécessite le téléphone : prépare tout, puis demande-moi.
- Un choix d'architecture est ambigu et coûteux à défaire : propose-moi deux ou trois options avec tes recommandations, puis attends.

Commence par la phase 0.
