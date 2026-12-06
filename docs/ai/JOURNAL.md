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

## 2026-12-04 — Phase 1 (analyse)

- Quatre sous-agents en parallèle : audit boot/noyau/pilotes, audit GPU/outillage, étude REF_KERNEL, étude REF_METAL.
  Plusieurs affirmations vérifiées à la main (patches 0104 et 0107 à hunks vides, `compatible = samsung,beyond2lte`,
  fichiers présents seulement dans `xnu/`, `build-mesa.sh` qui efface `src/compiler/air`).
- Trouvé en plus : des modifs Mesa et Mu vivent seulement dans des arbres de build. Elles sont sauvegardées dans `backups/`
  (le diff Mesa contre l'archive 25.0.7 fait 68 fichiers et contient bien B1L-0422/0459/0463).
- La référence ne vise aucun Exynos. On reprend sa méthode (overlay + patchs thématiques + aller-retour vérifié, boot-args
  documentés, logcheck, tests hôtes), pas ses pilotes.
- Plan : `docs/analysis/REFACTOR_PLAN.md`, 14 chantiers et 7 décisions (D1..D7) à faire trancher.

## 2026-12-04 — Phase 2

- `tools/srctree.py` remplace `prepare-xnu.sh` : noyau, Mesa (`gpu/mesa`), Mu et Mu_Basecore se reconstruisent depuis le dépôt (verify identique).
- Mesa : build à froid 7 min 24 s ; `MESA_GIT_SHA1_OVERRIDE=` garde la chaîne « Mesa 25.0.7 » ; libOSMesa et libhakiosair identiques
  octet par octet à `build-mesa` (`fb7dfef`).
- D3 : photo dans `config/local/`, payload SpringBoard régénéré au build (`6d78e70`). Séries et chemins machine retirés.
- Licences (D5) : `LICENSES/` + `NOTICE.md` ; l'en-tête SPDX d'un fichier prime (205 fichiers sont déjà en BSD-2-Clause).
- Build iOS réparé : `XNU_TARGET_OS_OSX` n'est défini que pour macOS ; `B2L_TARGET_MACOS` (0/1) dans `mach_loader.c`.
  Build incrémental 2 min 45 s.
- `tests/run.py` : la vraie baseline est 27/83 (et non 45). `build-bicomp.sh` sait maintenant créer `build-host-pan`.
- Restructuration : 244 `git mv` purs, puis chemins ; arbres xnu et Mesa identiques, mêmes 27 tests verts.

## 2026-12-04 — Fin de phase 2 et début de phase 3

- Build macOS à froid : OK en 10 min. Les tests périmés sont réparés : 81 OK, 3 sautés, 0 échec.
- Loader : `srctree` récupère maintenant les sous-modules de Mu_Basecore (`SUBMODULES=`), `build-efi.sh` crée `Conf/`.
  `XnuLoader.efi` reconstruit depuis le dépôt = celui de `mu-work-b1l-touch`, octet par octet.
- Supprimés (l'historique Git les garde) : l'appli EFI BootSurvey (jamais embarquée) ; la lecture du noyau et de la graine
  sur le volume EFI (jamais utilisée) ; l'option `b2l_pacga_siphash` (lue par aucun code noyau). Loader : 505 344 → 503 808 octets.
- Gardé : le refus des images `B2LXNU01` (ce n'est pas du code mort). Le diagnostic batterie de B1L-0439 reste tant que
  l'enquête macOS n'est pas close.

## 2026-12-05 — B1L-0473 : loader nettoyé testé sur le téléphone

- Le firmware Mu se reconstruit depuis le dépôt : `SUBMODULES=` dans `boot/firmware/mu/UPSTREAM` (Binaries, Common/Mu,
  Mu_OEM_Sample, Silicium-ACPI, openssl). Témoin avec l'ancien loader : 63 modules sur 64 identiques à ceux de la 0472 ;
  le dernier (SmBiosTableDxe) ne diffère que par la date de build.
- Image 0473 = 0472 (mêmes noyaux iOS et macOS, même OS par défaut) avec seulement le nouveau loader.
  BOOT avant flash = 0472 (134217c0…), relue après flash = 9418fc50… (BOOT-OK). Accord du propriétaire : « Oui, flashe ».
- Résultat : port USB série 75 s après le redémarrage, iOS jusqu'à l'interface (SpringBoard, Réglages, Wi-Fi, batterie),
  aucune panique dans 60 s de journal. macOS non testé.
- Retour arrière possible : `beyond2lte-ios/out/b1l-metal-0472/boot.img`.

## 2026-12-05 — logcheck et constantes du loader

- `tools/logcheck.py` : table des pilotes faite par un sous-agent (préfixes, phrases « monté » et « arrêté », fichier:ligne),
  vérifiée sur trois vrais journaux (0442 complet, 0472 macOS relu de SYSTEM, 0473 iOS par USB). Sur 0442, tous les
  pilotes sont `ok` ; « /bluetooth missing » n'est qu'informatif et a été retiré des motifs d'arrêt.
- Loader : PMU, PERIC0 et ALIVE viennent de `b2l_soc.h` ; `XnuLoader.efi` identique octet par octet.
- Question du propriétaire (lenteur et journaux GPU) : ~75 lignes noyau/s dont ~39 GPU, chemin sans verrou ni attente →
  estimé < 1 % CPU, non mesuré. Vu au passage : ~70 processus ouvrent le GPU en une minute, 133 lancements de xpcproxy.
- Processus qui redémarrent (journaux USB de la 0473) : la rafale de la 1re minute (133 xpcproxy, ~70 ouvertures du GPU)
  est le démarrage : apps, widgets et extensions qui se lancent. En régime établi : 24 xpcproxy/min, aucune ouverture
  du GPU, même liste de 312 processus à 60 s d'écart, mais wifip2pd et fairplayd.H2 relancés toutes les 10 s.

## 2026-12-05 — Fin du lot de phase 3 hors téléphone

- `B2LFramebuffer.cpp` : DPP, DECON et DMA nommés une fois. `b2l_metal_set.h` : set et plug-in Metal en un seul endroit.
  Piège : un `#include` ajouté dans `b2l_userspace_seed.h` décale `__LINE__` des sites de zone (`zone_site_register_N`) ;
  l'include va dans `b2l_persona_seed.c`. Noyau iOS identique ensuite.
- Il reste l'identité de carte (S10 au lieu de S10+ dans l'image BOOT), qui demande un test sur le téléphone.

## 2026-12-05 — Phase 4 : architecture GPU et plan

- `docs/gpu/ARCHITECTURE.md` : la pile actuelle, les symptômes vus par le propriétaire avec leur cause probable, la cible
  et le plan G0–G7. Le document s'appuie sur deux sous-agents : notre pile comparée aux symptômes, et HakiOS
  (`common` e72c3edd, `mtk` Mali-G52).
- Décision proposée : garder la génération 1 (Gallium/panfrost) et reprendre de HakiOS, sous MIT :
  - la synchronisation par surface (`surfaces.cpp`, branche mtk) ;
  - le frontal AIR ;
  - les chemins CA et le modèle de fin de tâche.
- Cause principale des icônes, des widgets et des symboles du Control Center : ces processus n'ont pas le GPU (repli CPU
  choisi contre les formes cassées). Les widgets sont un problème d'extensions (« Extension not found »), pas de GPU.
- Rien n'est mesuré sur le téléphone à ce stade. La première mesure est G0 (démarrage avec `b2l_gpu_icons=1`, flash avec accord).

## 2026-12-05 — G0 : B1L-0474, le GPU rendu à SpringBoard, iconservicesagent et chronod

- Image 0474 = 0473 (même noyau iOS 92019fcd…) + `b2l_gpu_icons=1` sur la ligne iOS du loader, iOS par défaut au menu.
  BOOT avant = 0473 (9418fc50…), après = 8e935a44… (BOOT-OK). Accord du propriétaire : « Oui, build et flashe ».
- Résultat :
  - SpringBoard reçoit le device Mali ;
  - le dock est dessiné ;
  - la 3e rangée d'icônes est coupée (seule une bande en bas) ;
  - une icône de la 2e rangée est un carré gris ;
  - les widgets sont des formes noires cassées.
- Plantage : SpringBoard s'arrête par SIGABRT dès que RenderBox demande un sampler à filtre 2 (bicubique) : « precondition
  failure: unable to allocate sampler state: 4 », refusé par le compilateur (« filters 2 and 2 »).
  - Au 1er démarrage : 3 fois en 11 s, puis launchd redémarre le téléphone (« critical process crashes: SpringBoard »).
  - Au 2e démarrage : l'accueil tient, mais l'ouverture du Control Center provoque le même plantage et le même redémarrage.
- Le correctif existe déjà dans `hakiosmetal_air.m` (B1L-0466, filtre > linéaire dessiné en linéaire), fait pour macOS.
  Le pilote iOS installé (set v169) ne l'a pas : aucune ligne `B2L SAMPLER` dans le journal.
- Suite : reconstruire le set Metal iOS (v170) avec ce correctif et l'installer sur SYSTEM, ce qui demande l'accord du
  propriétaire. En attendant, la 0473 permet de revenir à l'état stable.

## 2026-12-05 — B1L-0475 : set Metal v170, le GPU tient dans SpringBoard

- Set iOS v170 (`scripts/build-metal-scion.sh`, Mesa du set v169) installé sur SYSTEM par `scripts/system-add-set.sh`
  (5 blocs de 4 Mio écrits et relus, SYSTEM-OK). Noyau : seuls les noms v169 → v170 changent. BOOT 0474 → 0475
  (5e6bca28…, BOOT-OK). Accord du propriétaire : « Oui, installe v170 ».
- Journal : « B2L SAMPLER: min/mag filter 2/2 drawn as linear » dans SpringBoard et iconservicesagent ; plus aucun
  « unable to allocate sampler state » ni plantage de SpringBoard en 100 s, Control Center ouvert compris.
- Accueil : Calendrier (« Sat 5 »), Horloge (cadran vivant), Notes, Rappels, News, dock : tout est dessiné, plus
  d'icône coupée ni de carré gris. Widgets toujours noirs (extensions introuvables, hors GPU).
- Control Center : il s'ouvre ; les modules sont là, mais il manque toujours des glyphes (lecture/avance/recul,
  haut-parleur du curseur de volume, plusieurs ronds de la rangée du bas) et l'avion reste en traits.

## 2026-12-05 — B1L-0476 : set v171, compteurs d'usage des surfaces, attente au verrou

- Set v171 installé sur SYSTEM (6 blocs de 4 Mio écrits et relus) ; BOOT 0476 (59ef0127…, BOOT-OK). Accord du
  propriétaire : « Oui, flashe ».
- Noyau : compteurs d'usage des IOSurface (page d'état +0x18, pièges 0/1), verrou qui attend la tâche GPU de la
  surface (500 ms), nouvelles tentatives d'allocation Mali ; pilote : lignes « B2L SWIZZLE ».
- Résultat : démarrage sans plantage, mais aucune différence visuelle (traits sur les icônes, icônes vivantes
  tardives). Aucune ligne « lock … without its GPU job », « made after waits » ni « SWIZZLE » dans 150 s de journal.
- Style d'icônes transparent : iconservicesagent tué par jetsam (raison 7, limite par processus) avec ~150 Mo de
  tampons Mali ; ses dernières images sont vides (tout à zéro) : icônes vides, 2 ou 3 dessinées.
- `scripts/system-add-set.sh` passe aux empreintes par bloc (le téléphone hache SYSTEM sur 8 cœurs, seuls les blocs
  changés sont lus), d'après `b1l-tools/system-add-fast.sh`. Pas encore mesuré.

## 2026-12-05 — B1L-0477 : copies de surfaces pour backboardd, limite mémoire des démons d'icônes

- Noyau seul (set v171 inchangé) ; BOOT 0477 (5347d2d2…, BOOT-OK). Accord du propriétaire : « Oui, flashe ».
- Copies (d'après HakiOS `gpu_client_snapshot` et 02f5fc1e) : backboardd lit une copie des petites surfaces (≤ 1 Mo)
  d'iconservicesagent, SpringBoard et chronod, refaite quand l'image est complète ; `b2l_snap=0` l'annule. Journal :
  24 copies créées, 23 rafraîchissements, 2 gardées pendant un dessin.
- Limite mémoire d'iconservicesagent et chronod portée à 384 Mo à l'ouverture du GPU (`memorystatus_set_memlimits`, 0).
- Résultat :
  - les traits restent sur les icônes dessinées : les copies ne les corrigent pas ; la cause est dans le dessin
    même (iconservicesagent), pas dans la lecture par backboardd ;
  - iconservicesagent dépasse quand même 384 Mo et il est tué deux fois en 2 minutes (raison 7) alors que ses tampons
    Mali ne font que 130 à 180 Mo : sa mémoire grossit ailleurs (pilote, copies de textures). Les icônes disparaissent
    à chaque mort puis reviennent une à une, comme l'a vu le propriétaire ;
  - style transparent : les symboles (masques en niveaux de gris) et les chiffres de l'Horloge manquent, comme les
    glyphes du Control Center.
- Suite : analyse mémoire et vitesse de toute la pile GPU (demandée par le propriétaire), avant le prochain build.

## 2026-12-05 — B1L-0478 : mémoire et vitesse du GPU d'après HakiOS (M0, M1, M2, V1, set v172)

- Set v172 installé par le nouveau `scripts/system-add-set.sh` : **92 s** (empreintes par bloc, 6 blocs écrits et
  relus) au lieu d'une dizaine de minutes. BOOT 0478 (e8021642…, BOOT-OK). Accord du propriétaire : « Oui, flashe ».
- Noyau : fermeture différée des tampons (le fil Mali les retire entre deux tâches), tampons ≥ 256 Ko gardés pour le
  même programme, équité (hors backboardd, une tâche en avance, 30 ms au plus), empreinte par client toutes les 60 s.
- Set v172 : pool de textures plafonné à 32 Mo hors backboardd ; constantes poussées en registres (`B2L_PAN_PUSH_ALL`)
  et pas de CRC de tuiles (`PAN_MESA_DEBUG=nocrc`), d'après la version Mali de HakiOS ; nouveau cache de shaders.
- Mesuré (backboardd, par tranche de 10 s, 0477 → 0478) :
  - fermeture (0x09) : ~1 000 ms au total, 1,5 ms en moyenne → **20 ms au total, 30 µs en moyenne** ;
  - création (0x42) : 1,7–2,3 s, 2,7–3 ms en moyenne → 0,6–1 s, 0,8–1,4 ms ; tampons gardés : 17 redonnés pour
    76 créés (beaucoup de tailles différentes, à améliorer) ;
  - équité : 676 envois ont attendu leur tâche précédente, 436 ms en tout (hors backboardd).
- Mémoire (60 s après le démarrage) : iconservicesagent **18 Mo** d'empreinte (5 Mo projetés depuis le noyau),
  aucun processus tué pour sa limite. backboardd : 742 Mo, dont 561 Mo de mémoire propre (CPU) et 168 Mo projetés.
- Accueil : toutes les icônes dessinées, pas de traits visibles sur la capture (style par défaut).
- Étude de la fusion des passes : panfrost fusionne déjà les encodeurs de mêmes cibles ; les 195–320 passes viennent
  des dépendances (lecture d'une cible encore en attente). Prochaine étape : les compter par raison.

## 2026-12-05 — B1L-0479 : attente de chaque flip, images non finies sautées, pas de push dans backboardd (set v173)

- Set v173 installé (65 s, 5 blocs écrits et relus), BOOT 0479 (22e56efa…, BOOT-OK). Accord du propriétaire :
  « Oui, flashe ».
- Noyau : chaque flip zero-copy attend que le DECON le prenne (20 ms au plus, compteur des retards) ; une image dont
  la tâche GPU n'est pas finie en 100 ms n'est pas montrée (compteur) ; la première copie d'une surface d'icône attend
  son auteur jusqu'à 5 ms. Set v173 : pas de `B2L_PAN_PUSH_ALL` dans backboardd.
- Retour du propriétaire : **aucune différence visible**.
- Mesuré (40 s de journal) : 131 flips en 10 s, **aucun en retard, aucune image sautée** : les déchirures ne viennent
  donc pas de l'ordre des flips, mais du contenu des images. La neige de l'Horloge reste sans push dans backboardd :
  le push n'en est pas (seul) la cause. backboardd : empreinte 1 286 Mo (742 en 0478, page différente : App Library).
  Équité : 1 180 attentes, 1 988 ms. Les surfaces d'icônes (format RGhA, demi-flottants) ne se capturent pas par
  `sshot`.

## 2026-12-05 — B1L-0480 à 0482 : les vrais premiers résultats (étape 0 : mesure)

- 0479 et 0480 n'avaient jamais tourné : `srctree.py kernel assemble` refusait (arbre resté en 0478), et la sortie
  tronquée le cachait. Le noyau gardait le set v172. 0481 : arbre forcé (seuls les 3 fichiers des commits 0479/0480
  différaient), noyau vérifié (`b2l-metal-v174` dans le binaire). Flashé avec l'accord du propriétaire.
- 0481 : backboardd plante deux fois à l'ouverture du Centre de contrôle (`pan_legalize_format` ←
  `panfrost_batch_add_surface`) : `rwa_texture_view` recopiait la surface de rendu gardée (0480) sans référence.
  Au 3e démarrage, le noyau repasse backboardd au rendu CPU (copies au CPU de 77 ms par image, `phys 0`).
- 0482 (set v175, BOOT bc001773…) : vue = surface à elle. Plus de plantage ; premier démarrage ~1 min sans image
  (compilation des shaders avec la nouvelle bibliothèque).
- Mesures 0482, Centre de contrôle, curseur de luminosité bougé (backboardd, par 10 s) :
  - 42 images/s (53–59 avec des gestes rapides), contre 13–25 avant ;
  - passes : 5 à 23 par image (commit 290–465, lecture d'une cible en attente 977–2610, écriture sur une cible en
    attente 393–931, barrière 20–92) — loin des 195–320 notés en 0385 ;
  - attente du DECON à chaque flip (0479) : 2,1 à 3,8 s sur 10 s, ~8,7 ms par image : le plus gros coût mesuré ;
  - aucune copie CPU, empreinte de backboardd 1 468 Mo (461 Mo sur l'accueil juste après le démarrage).
- Visuel : Horloge sans neige mais sans chiffres ; verre du Centre de contrôle dessiné avec ses bords ; beaucoup de
  glyphes des boutons manquent ; widgets noirs.

## 2026-12-05 — B1L-0484 : diagnostic de l'affichage et réveils du pilote Metal

- Pilote (set v176) : les deux minuteurs posés par tampon de commandes (2 s, 30 s) remplacés par une liste balayée une
  fois par seconde ; les fonctions de fin d'un tampon livrées en un seul passage. Lignes `B2L WAKE` (backboardd) et
  `B2L ZC: B1L-0484` (noyau) toutes les 10 s. Commit 2720e2c, BOOT 4286448c…, flashé avec l'accord du propriétaire.
- Mesuré (Centre de contrôle, curseur de luminosité, par 10 s) :
  - 182–246 commits, 1 balayage par seconde au lieu d'environ 2 minuteurs par commit ;
  - 113–237 flips (11–24 images/s affichées), **tous attendus** : 0,9 à 2,5 s d'attente par 10 s, ~8–10 ms par flip ;
  - **1 seule surface de balayage** allouée par backboardd ; les 2 adresses affichées sont cette surface et la surface
    du noyau (`fSurface`). backboardd tourne donc en double tampon : la condition du triple tampon de 0483 (≥ 3
    surfaces) ne peut jamais être remplie, et l'envoi sans attente avec 2 tampons redonnerait les déchirures ;
  - ~230 notifications vsync par seconde (environ 4 clients à 60 Hz) ;
  - passes : lecture d'une cible en attente jusqu'à 3 616, écriture sur une cible en attente jusqu'à 1 337.
- Gain CPU et chaleur non mesuré (pas de ligne B2L PROF comparable dans cette capture).

## 2026-12-06 — B1L-0485 : cibles DontCare effacées au lieu d'être rechargées

- Constat : la plupart des passes sont imposées par CoreAnimation (une cible dessinée puis relue par le flou) ; ce
  qu'on peut réduire, c'est ce que chaque passe lit et écrit en mémoire.
- Pilote + Mesa (set v177, commit 961eacf, BOOT a2d8f40c…, flashé avec l'accord du propriétaire) : une attache en
  `MTLLoadActionDontCare` dont le lot panfrost n'a encore rien dessiné commence par un effacement de tuiles (gratuit)
  au lieu de relire l'image (`panfrost_b2l_dontcare`, pan_job.c). Un lot qui a déjà dessiné garde ses pixels (leçon
  de 0332). `B2L PASSES` donne maintenant les tuiles relues/écrites (nombre, Mpx) et les DontCare effacés.
- Mesuré (Centre de contrôle, curseur de luminosité, même geste qu'en 0484, par 10 s) :
  - 299 à 421 flips (30 à 42 images/s) contre 113 à 237 (11 à 24) en 0484 ;
  - passes : commit 292–382, lecture d'une cible en attente 417–482, écriture 124–144 (environ 2,6 par image,
    contre ~27 en 0484) ;
  - mémoire : 1 810–2 276 Mpx relus et 3 665–4 606 Mpx écrits par 10 s (~6 Mpx relus et ~12 Mpx écrits par image,
    l'écran fait 4,4 Mpx) ; ~400 chargements DontCare effacés par 10 s (pages musique/démarrage) ;
  - l'attente de l'écran reste : 3,4 à 3,7 s par 10 s, ~9 ms par image : c'est maintenant le frein principal.
- Réserve : la baisse des passes est plus forte que ce que les DontCare seuls expliquent ; la scène peut différer un
  peu (page du Centre de contrôle). À confirmer sur d'autres écrans.

## 2026-12-06 — B1L-0486 et 0487 : écritures, attente de l'écran, triple tampon de CoreAnimation

- 0486 (set v178, BOOT 641483b0…) : abandon des écritures (`storeAction DontCare` et memoryless) avec une garde « lot
  partagé », et flip sans attente avec deux tampons (le pilote attendait l'écran à `-commit` via `kern.hakios.zc_busy`).
  Retour du propriétaire : **le jaune est revenu**, **des icônes du Centre de contrôle clignotent** (luminosité),
  **aucun gain de fluidité**. Mesuré : 26–33 images/s, l'attente passée de l'échange au pilote (1–1,8 s par 10 s).
- Analyse de QuartzCore 23G90 (désassemblage) : `tripleBuffered` = latence de présentation non nulle ; réglages
  `CA_FORCE_TRIPLE_BUFFERED_LATENCY`, `CA_LOG_TRIPLE_BUFFERING` présents ; QuartzCore attend aussi des rappels relbuf
  que le noyau n'envoie pas (voir OPEN_QUESTIONS). backboardd tournait avec `CA_DISABLE_ASYNC*` (contournement du rendu
  CPU, B1L-0013).
- 0487 (set v179, BOOT 8c337022…, commit bcd9617, flashé avec l'accord du propriétaire) : abandon des écritures et flip
  sans attente retirés ; `CA_FORCE_TRIPLE_BUFFERED_LATENCY=1` + `CA_LOG_TRIPLE_BUFFERING=1` ; plus de `CA_DISABLE_ASYNC*`
  avec le rendu GPU.
- Mesuré en 0487 (Centre de contrôle, curseur) : **37,8 à 48,9 images/s** (26–33 en 0486, 30–42 en 0485) ; pas de
  jaune sur la capture. CoreAnimation n'a **pas** pris de 3e tampon (toujours 1 surface de balayage) et n'a rien
  journalisé sur le triple tampon dans la capture USB.
- Profil CPU de backboardd en 0487 (symboles du noyau 0487) : échantillons noyau 13 600–17 000 par 10 s contre
  6 700–8 800 en utilisateur. Le noyau tourne surtout dans les files de travail GCD : verrou `workq` disputé
  (`lck_ticket_contended` sous `workq_unpark_continue` / `workq_park_and_unlock`, ~2 800 échantillons), réveils de
  threads, attentes de barrière GPU (`hakios_mali_wait` par `HakiosMaliUserClient::externalMethod`, ~1 500) et
  l'attente de l'écran (`b2l_zc_show`, ~650).

## B1L-0488 — attente de l'écran dans SwapWait, barrières sur un thread fixe (2026-12-06)

- **Changements :**
  - noyau : un échange d'image rend la main, et le `SwapWait` suivant (appelé par QuartzCore dans `can_update_`) attend l'écran ;
  - pilote Metal : les barrières GPU sont attendues sur un thread fixe `b2l.metal.fences`, et non plus sur une file GCD ;
  - set v180 ; BOOT `1aabdf40…`.
- **Analyse 0487 qui a guidé le build :**
  - attente de l'écran : 4,8 s sur 10 s ;
  - verrou Mesa : 1 ms d'attente sur 5 s ;
  - rejeu du `-commit` : ~6 % du temps ;
  - l'interruption GPU reste éteinte, d'après les mesures de 0385.
- **Mesure (Centre de contrôle, curseur de luminosité) :**
  - le mode marche : 416 échanges sur 416 laissés à `SwapWait`, aucun retour à l'ancien mode ;
  - mais CA appelle `SwapWait` presque aussitôt : ~6 à 9,5 ms d'attente par image, l'attente a seulement changé de place ;
  - 39 à 41,6 i/s, contre 37,8 à 48,9 en 0487 : pas de gain mesuré.
- **Nouveau :** dans une fenêtre de 10 s, le noyau a vu 3 surfaces scan-out et a basculé en mode async (0483).
  - Les échanges n'ont pourtant touché que 2 adresses, et le pilote a fait 4234 lectures « occupé ».
  - Risque de clignotement, à confirmer à l'œil.
  - Verrou Mesa : 1067 ms d'attente sur 5 s dans cette fenêtre.
- **Capture :** pas de jaune, et la même image qu'en 0487.

## B1L-0489 et 0490 — apps et CPU (2026-12-06)
- 0489 (flashé) : lignes `B2L EXIT` (fin de chaque processus : signal, statut, raison), commande `top` sur la console USB, réponse « sandboxé » aux services BlastDoor de Messages.
- Mesure au repos sous 0489 : 2 % des 8 cœurs, dont `kernel_task` à 16 % d'un cœur.
- 0490 (compilé, pas flashé) :
  - profileur `b2l_prof` éteint par défaut (`b2l_prof=1`) ;
  - fils de `kernel_task` ajoutés à `top` (`usb: ktop`) ;
  - bit `AT_PATH` dans la réponse AMFI à dyld pendant les captures USB (cause du plantage de Podcasts) ;
  - test Metal injecté dans Dictaphone coupé (`b2l_metal_app=1`) ;
  - ligne `B2L SPAWNFAIL` pour les lancements refusés.
- Détails : `docs/apps-etat.md`.
