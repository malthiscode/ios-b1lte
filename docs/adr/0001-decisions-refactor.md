# ADR 0001 — Décisions de cadrage du refactor (D1..D7)

Date : 2026-12-04. Statut : acceptée par le propriétaire (« Oui, toutes »).
Contexte : `docs/analysis/REFACTOR_PLAN.md` §1, et `GAP_ANALYSIS.md` pour l'état comparé du port et des références.

| # | Décision | Alternatives écartées | Conséquences |
|---|---|---|---|
| D1 | Notre code noyau est rangé par sujet (`drivers/`, `gpu/kernel/`, `platform/s10/`, `kernel/overlay/`). Le fichier `kernel/places` dit, pour chaque dossier, où ses fichiers vont dans l'arbre xnu | Un miroir unique de xnu (`kernel/overlay/` seul) | `kernel/kernel.py` lit `places` ; un déplacement de fichier exige au plus une ligne de `places` |
| D2 | Les identifiants `b2l`/`beyond2lte` restent dans le code. Seule l'identité de la carte (manifeste, DTB) est corrigée ; le `compatible` du DT ne change qu'après un essai sur le téléphone | Tout renommer en `b1l`/`s10` | Le préfixe est expliqué dans `GLOSSARY.md` |
| D3 | La photo du propriétaire et les numéros de série sortent de l'arbre (`config/local/`, ignoré). Le payload SpringBoard est généré au build. L'historique n'est pas réécrit | Les garder ; réécrire l'historique | Cette branche ne se pousse jamais telle quelle. On publie via `ios-b1lte`, après une vérification automatique |
| D4 | Les modifications de Mu deviennent une série de patches dans le dépôt, sur un Mu épinglé | Un fork Mu séparé | Une seule source de vérité |
| D5 | Licences : APSL-2.0 pour le code qui modifie xnu, MIT pour les outils et la doc, avec `LICENSES/` et `NOTICE.md` | — | `B2LWifi.cpp` (structure de bcmdhd, GPL), scion (MIT puis APSL chez eux) et la branche `mtk` sont à vérifier avant toute publication |
| D6 | Le double démarrage macOS reste dans le périmètre, avec deux cibles noyau | Le mettre en pause | La recette macOS est écrite dans le Makefile |
| D7 | GPU : on nettoie la génération 1 (Gallium/panfrost) et on isole l'interface avec le noyau (Transport). La génération 2 sera un chantier à part, décidé sur mesures | Passer tout de suite à la génération 2 de HakiOS | Moins de risque ; les gains CPU de la génération 2 sont repoussés |
