# Analyse des écarts : notre port vs les références

Références : REF_KERNEL = `hakios-xnu-kernel@e72c3edd` ([étude](REF_KERNEL_STUDY.md)),
REF_METAL = `hakios-metal@d36f329` puis `components/metal` de REF_KERNEL ([étude](REF_METAL_STUDY.md)).
Rappel : la référence ne vise **aucun Exynos**. On reprend sa méthode et son outillage, pas ses pilotes Qualcomm. Le seul
Mali (G52) est sur sa branche `mtk`, sans licence visible : on n'y prend que des idées.

Priorité : P0 = bloque tout le reste, P1 = ce refactor, P2 = plus tard. Risque = risque de régression sur le téléphone.

| Sujet | Mon port | Référence | Écart | Action proposée | Prio | Risque |
|---|---|---|---|---|---|---|
| Source du noyau | overlay + 73 patches + modifs directes dans `xnu/` ignoré ; non reproductible | `kernel/UPSTREAM` + `overlay/` + 7 patchs thématiques + `series` ; `assemble`/`export`/`verify` aller-retour octet pour octet (`kernel/lib.sh`) | Majeur | Rapatrier `xnu/` dans le dépôt, puis adopter assemble/export/verify (réimplémenté, même commit `ac9718fb`) | P0 | Faible (vérifiable hors téléphone : arbre identique) |
| Mesa / traducteur AIR | `apply.py` (4 410 lignes de remplacements) + modifs dans `build-mesa/` seulement | Mesa épinglé (`components/upstream.dts`) + patchs | Majeur | Versionner le diff Mesa en série de patchs, épingler Mesa et la référence | P0 | Faible (arbre Mesa identique) |
| Firmware Mu | 34 modifs non commitées hors dépôt ; `prepare-boot-firmware.py` modifie Mu par remplacement de texte | chargeur dans le dépôt (`arch/arm64/boot/`) | Majeur | Patches Mu versionnés dans `boot/firmware/`, Mu épinglé | P0 | Faible si le FD est identique octet pour octet |
| Outillage | `b1l-tools/` hors dépôt, chemins et série en dur, pas de `--help` | `tools/`, Kconfig/defconfigs, `check-publishable` | Majeur | `tools/` + Makefile unique + `config/local` (ignoré) | P1 | Moyen (flash : garder les gardes existantes) |
| Build iOS | cassé (`mach_loader.c`) ; macOS sans recette | build par cible | Bloquant | Corriger avec `#if`, ajouter `make kernel-ios` et `make kernel-macos` | P0 | Faible (compile) / moyen (boot iOS à vérifier) |
| Patches | 0104/0107 invalides, 0056 annulé par perl, 0100..0113 hors liste | série cohérente vérifiée | Majeur | Régénérer par `export` depuis l'arbre réel | P0 | Faible |
| Description de la carte | adresses répétées dans les pilotes, DT écrit à la main dans le loader | `board.dts` + `soc.dtsi` → tables générées pour noyau/chargeur | Majeur | `platform/s10/` : un en-tête de constantes d'abord, générateur plus tard (schéma Exynos à écrire) | P1 (en-tête) / P2 (générateur) | Moyen |
| Identité de carte | DTB et manifeste S10+, `compatible = samsung,beyond2lte` | identité par appareil | Moyen | Corriger le manifeste et le `B2L_BOARD` ; ne changer le `compatible` du DT qu'après un test sur le téléphone | P1 | **Élevé** (les pilotes peuvent matcher la chaîne) |
| Ligne de commande / boot-args | codée dans `XnuLoader.c:382-391`, options mortes, sans doc | `name=` commenté dans le code, page générée et vérifiée en CI, defconfigs, test de taille de `boot.h` | Moyen | Inventaire, doc générée, retrait des options mortes, test de taille | P1 | Faible |
| Journalisation | USB série (`b2l-usb.py`), journal persistant | `logcheck.py --against`, logdump, retour au chargeur | Moyen | `tools/logcheck` pilote par pilote sur nos journaux USB | P1 | Nul |
| Pilotes en étapes | boot-args `b2l_*` au cas par cas | `drv=N`, `drv_only=K`, `-1` = lecture seule | Faible | Convention à suivre pour les nouveaux pilotes | P2 | Nul |
| Ordonnanceur / AMP | patch 0053 « three-tier edge scheduler » | `__ARM_AMP__` + `cluster-type` E/P (de 46 à 69 i/s mesuré chez eux) | À mesurer | Comparer avec notre 0053, mesurer avant de changer | P2 | Moyen |
| Base de temps | compteur 26 MHz | émulation 24 MHz (`d059dc21`) | À étudier | Vérifier si iOS se trompe chez nous (minuteries) avant toute action | P2 | Moyen |
| arm64e / PAC | émulation maison (0006, 0056, 0108) | `pacstrip`, `a64emu`, `fips26.py` | À comparer | Comparer sans remplacer ; `fips26.py` sert le plan corecrypto | P2 | Élevé |
| Tests | 83 scripts, 38 cassés, pas de lanceur | workbench + fakekernel, `MAINTAINERS` → tests à lancer | Majeur | Un lanceur unique, réparer ou supprimer chaque test cassé (avec la raison) | P1 | Nul |
| Doc pour IA | aucune (`AGENTS.md`/`CLAUDE.md` absents) | doc abondante, `Documentation/` | Majeur | Phase 7 du brief | P1 | Nul |
| **GPU : architecture** | génération 1 : Metal → Gallium/panfrost (Mesa) → `HakiosMali` | génération 2 : cœur C++ qui écrit le flux de commandes, Mesa = compilateur seulement, couche Transport isolée | Majeur | Garder la génération 1 tant qu'elle marche ; isoler d'abord une couche Transport (ABI) ; décider de la génération 2 sur mesure | P1 (Transport) / P2 (gen 2) | Élevé |
| GPU : sécurité du pilote | un seul AS, ouverture libre, IOSurface par ID, use-after-free possible, TOCTOU, verrou tenu pendant les attentes, sélecteurs morts 0x7c/0x7f | ABI courte calquée sur Linux, refus bruyant, quarantaine après faute | Majeur | Corriger UAF/TOCTOU/verrou, retirer 0x7c/0x7f, borner les tailles ; AS par processus en P2 | P1 | Moyen |
| GPU : nom du set | v169 codé à environ 9 endroits | — | Moyen | En-tête généré `b2l_metal_set.h`, une seule source | P1 | Faible |
| GPU : init / DVFS | Mali mis en route deux fois, gouverneur mort, 26 MHz rapportés | — | Moyen | Une seule mise en route, vraie fréquence rapportée ; gouverneur seulement si mesuré utile | P1 | Moyen |
| GPU : performance CPU | pas d'arène `setBytes`, pas de recyclage mesuré | arène 64 Ko, slabs, recyclage : 40 → 5 µs par draw | À mesurer | Profiler d'abord (phase 6) | P2 | Faible |
| GPU : performance GPU | un job à la fois, L2 vidé à chaque job, ~195-320 passes/image | présenter à la complétion, garder 4 IOSurface | Majeur | IRQ job + `JS_HEAD_NEXT` (déjà au plan ui-perf), moins de flush L2, moins de passes | P2 | Moyen |
| GPU : shaders | cache Mesa par processus, pas d'archives binaires | cache disque amorcé dans l'image, spécialisation des uber shaders en arrière-plan | Moyen | Cache disque d'abord | P2 | Faible |
| GPU : tests | quelques tests AIR, aucun test de l'ABI ni des tables de pages | faux GPU strict, balayage de `.metallib`, comparaison d'images | Majeur | Tests ABI/MMU sur l'hôte, puis comparaison d'images | P1 | Nul |
| GPU : patchs QuartzCore | adresses fixes pour iOS 23G90 | adresses par build iOS, vérifiées (`inj26.sh`) | Moyen | Table par build avec vérification | P2 | Faible |
| Hygiène | 246 `.before-*`, données personnelles, chemins `/opt/homebrew`, `-w` | `check-publishable` | Moyen | Supprimer (Git garde l'historique), sortir les données personnelles, compter les warnings | P1 | Nul |
| Licences | pas de LICENSE ; `bcmdhd` (GPL) cité dans `B2LWifi.cpp` ; scion MIT vs APSL à HEAD | `NOTICE.md` + `LICENSES/` par dossier | Moyen | `LICENSES/` + `NOTICE.md`, décision du propriétaire | P1 | Nul |
