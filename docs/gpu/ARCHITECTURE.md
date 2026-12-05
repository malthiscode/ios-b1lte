# GPU : architecture actuelle, problèmes visibles et architecture cible (phase 4)

Écrit le 2026-12-05. Sources :
- notre code ;
- les journaux USB de la B1L-0473 ;
- une capture du Control Center ;
- les photos du propriétaire ;
- `hakios-xnu-kernel` (branche `common` `e72c3edd` et branche `mtk`, qui porte un Mali-G52 de la même famille Bifrost que
  notre G76).

Les liens « symptôme → cause » sont des hypothèses tant qu'une mesure sur le téléphone ne les a pas confirmées.

## 1. La pile aujourd'hui (génération 1)

```mermaid
sequenceDiagram
    participant P as Processus (backboardd, apps)
    participant MTL as Metal.framework
    participant PL as Plug-in B2LMetalv169<br/>gpu/metal/b2l_metal_plugin.m
    participant DRV as Pilote scion<br/>gpu/metal/scion/hakiosmetal_air.m
    participant AIR as AIR→NIR→Bifrost<br/>gpu/mesa/air, panfrost
    participant K as HakiosMali (noyau)<br/>gpu/kernel/B2LMaliService.cpp, b2l_mali_core.c
    participant FB as Affichage<br/>gpu/kernel/B2LFramebuffer.cpp
    P->>MTL: MTLCreateSystemDefaultDevice
    MTL->>PL: IOAcceleratorES, MetalPluginName (B2LMetalAccel.cpp:72)
    PL-->>P: un device, ou nil pour les processus refusés (b2l_metal_plugin.m:53-55)
    P->>DRV: pipeline, encodeurs, commit
    DRV->>AIR: compilation (cache de shaders), refus = le dessin est sauté
    DRV->>K: SUBMIT 0x40 (hakios.drm.c:164), une tâche à la fois, L2 vidé à chaque tâche
    K-->>DRV: fin de tâche par scrutation, attente 0x7d
    P->>FB: SwapEnd : HakiosMaliDrawn(100 ms) dont le résultat est ignoré, puis b2l_zc_show (DECON) ou copie CPU
```

**Qui a le GPU.** Seul backboardd, qui compose tout l'écran, l'a, avec quelques apps.

Le plug-in **refuse** le GPU à SpringBoard, chronod, iconservicesagent, WidgetRenderer_Default, SBRendererService et
WebKit.GPU : ils dessinent au CPU. Ce repli a été choisi parce que les icônes dessinées au GPU sortaient en formes
bizarres. Le boot-arg `b2l_gpu_icons=1` rend le GPU aux trois premiers ; `b2l_gpu_all=1` le rend à tous, WidgetRenderer
compris.

Historique de ces « formes bizarres » (notes de build 0185, 0260 à 0263, 0269, 0292) :
- les pictogrammes dessinés en direct par RenderBox dans SpringBoard étaient coupés en diagonale (un triangle de chaque
  rectangle faux) ;
- deux causes ont été corrigées : le redémarrage de primitive 0xFFFF (0261) et les tampons remplacés sous leur
  pointeur mappé (0263) ;
- il restait que les icônes étaient justes au début, puis se recassaient « au bout d'un moment » ;
- le cache d'icônes écrit au GPU par iconservicesagent était juste. C'est donc le dessin en direct de SpringBoard qui
  casse, pas le cache.

Cause restante la plus probable, non prouvée : des copies émulées périmées. Les textures LIVE sont rafraîchies à
l'encodage et non à l'exécution. Une cible posée sur un tampon n'est remplie qu'une fois. Les cibles recyclées du pool
ajouté en 0311 et 0315 sont une nouvelle source de contenu périmé.

## 2. Symptômes et causes probables

| Symptôme | Cause la plus probable | Autres pistes |
|---|---|---|
| **S1** Contenu vivant des icônes absent (aiguilles de l'Horloge, date du Calendrier), icônes du dock en carrés gris | SpringBoard, iconservicesagent et chronod dessinent au CPU, et le rendu CPU d'Apple laisse ce contenu vide. Les builds 0184 et 0269 montraient déjà le même symptôme sans GPU. Le journal montre une surface d'icône 240x240 rafraîchie 63 fois avec une luminance nulle. | Formats que le service d'icônes demande et qu'on refuse (RGB10A2, RG11B10, RGB9E5, BGR10A2, XR) ; copie « LIVE » rafraîchie à l'encodage et non à l'exécution |
| **S1** Widgets noirs | Ce n'est pas le GPU : chaque widget écrit « Extension not found », puis « Content load failed ». Les extensions `.appex` ne sont sans doute pas enregistrées (apps placées dans /Applications par le noyau). | WidgetRenderer est aussi refusé (texte des widgets absent chez HakiOS sans GPU) |
| **S2** Symboles absents dans le Control Center (lecture, avance, recul, haut-parleur, rangée du bas) | L'interface du Control Center et les contrôles WidgetKit sont dessinés dans SpringBoard et chronod, au CPU | Symboles animés ou à valeur variable dessinés par RenderBox |
| **S2** Avion dessiné en traits | Le remplissage de chemin de CoreAnimation (`path_*` → couverture additive en R32F → `path_blit` par lecture du framebuffer) perd l'intérieur. Il ne reste que les bords. | Ordre de rastérisation entre primitives qui se recouvrent (corrigé chez HakiOS en 6edbd4e6) ; swizzle de texture ignoré partout (`hakiosmetal_air.m:4846-4873`) |
| **S3** Carrés gris qui clignotent autour du verre et des curseurs | Cibles de rendu recyclées (pool de 128) qui gardent les pixels d'une autre texture : elles ne sont effacées que si la première passe les charge | Masque SDF ou flou lu dans une copie LIVE périmée ; `IOSurfaceLock` qui n'attend pas le GPU (HakiOS 8aa0667c) |
| **S4** Traits noirs en diagonale, triangles, morceaux arrachés | Déchirure à l'affichage : après 8 retournements, `b2l_zc_show` n'attend plus que le DECON ait pris la nouvelle adresse. Il n'y a que 2 tampons, et CoreAnimation réécrit celui qui est encore affiché. Le vsync est un minuteur logiciel. | Image à moitié dessinée montrée après 100 ms ; une faute du GPU le réinitialise et perd la tâche sans erreur Metal ; état de rastérisation ignoré (cull, winding, depth bias : `hakiosmetal_air.m:7287`, :7767) |
| **S5** Images par seconde faibles | 195 à 320 passes par image (31 chez HakiOS), une tâche GPU à la fois, L2 vidé à chaque tâche, verrou Mesa global (commit 30-35 ms), copies CPU LIVE, flou d'arrière-plan à pleine échelle | Fil de fin de tâche à priorité normale (affamé dans le Control Center chez HakiOS) ; surface d'affichage ouverte et fermée à chaque image |

La branche `mtk` de HakiOS (Mali-G52) a eu exactement nos défauts « cassés » :
- icônes doublées ou coupées en deux ;
- pile de widgets dessinée comme un « H » ;
- bandes mélangées.

Tout disparaissait en mode entièrement synchrone. La cause : le chemin asynchrone réutilisait un état par image pendant
que le GPU le lisait encore. Leur correctif structurel est `userland/src/metal/surfaces.cpp` :
- une surface lue par un commit voit son compteur d'usage augmenté jusqu'à la fin du GPU ;
- une surface écrite reçoit une barrière « dessinée » que l'affichage attend.

Notre scion n'a ni ce compteur ni de `waitUntilScheduled` réel.

## 3. Architecture cible

On **garde la génération 1** (Metal → Gallium/panfrost → HakiosMali) et on la rend correcte :
- passer à la génération 2 de HakiOS, leur propre flux de commandes, voudrait dire réécrire le flux de commandes de
  panfrost pour Bifrost, un très gros travail ;
- leur branche Mali reste elle-même en génération 1 ;
- les morceaux génériques de la génération 2 sont repris, sous licence MIT : leur frontal AIR, `ca_paths.c`, le modèle de
  fin de tâche, le protocole de barrière par surface et les outils.

La cible a quatre couches aux contrats écrits :

1. **Plug-in (accès au device)** : il sert *tous* les processus qui dessinent.
   - Refuser le GPU à un processus doit rester un réglage de secours (boot-arg), pas le cas normal.
   - Chaque refus de shader ou de format écrit une ligne `refused:` qui nomme le processus et la fonction.
2. **Pilote Metal (scion)**, avec des règles de vie des ressources explicites :
   - compteur d'usage des IOSurface lues, de `commit` jusqu'à la fin du GPU ;
   - surfaces écrites marquées en attente dans le noyau ;
   - copies LIVE rafraîchies au moment du rejeu ;
   - cibles recyclées toujours effacées ou réservées aux textures memoryless ;
   - état de rastérisation complet, swizzle, formats empaquetés et XR ;
   - fil de fin de tâche en USER_INTERACTIVE et `waitUntilScheduled` réel.
3. **Compilateur** : frontal AIR→NIR mis à jour depuis leur `air_to_nir.c` (8 500 lignes contre 4 634 chez nous).
   - Il traite les phi de pointeurs et d'agrégats, les pointeurs numériques et les fonctions liées de RenderBox.
   - Un outil de balayage sur le Mac compte les refus par bibliothèque (`sweep`) avant tout flash.
4. **Noyau (HakiosMali + affichage)** :
   - une barrière « dessinée » par surface écrite ;
   - l'affichage attend cette barrière, ou abandonne le retournement au lieu de montrer une image à moitié dessinée ;
   - le retournement DECON attend le verrouillage (latch), avec 3 tampons ;
   - fautes GPU remontées à Metal ;
   - correctifs de l'audit : UAF, TOCTOU, verrou tenu pendant les attentes, sélecteurs 0x7c et 0x7f, une seule mise en
     route du Mali.
   - Ensuite seulement, la performance : `JS_HEAD_NEXT`, moins de vidages L2, moins de passes.

**iOS 27** : CoreAnimation n'y a plus de rendu OpenGL, et son rendu logiciel n'a ni le verre, ni les formes SDF, ni la
grande horloge. Le chemin Metal doit donc devenir le seul chemin, et les replis CPU et GLES doivent disparaître avant le
passage à 27. Les nouveautés Metal de 27 sont notées chez HakiOS (`Documentation/metal-plugin.md:114-126`).

## 4. Plan, une étape = un build + un test sur le téléphone (avec accord)

| Étape | Contenu | Vérification |
|---|---|---|
| G0 | Diagnostic sans code : démarrage avec `b2l_gpu_icons=1`, puis en mode synchrone s'il existe (sinon on l'ajoute) | captures de l'accueil, de l'Horloge et du Control Center ; compte des `refused` |
| G1 | Synchronisation : barrière « dessinée » respectée, retournement qui attend le DECON (3 tampons), compteur d'usage des surfaces, LIVE au rejeu, pool effacé | plus de déchirure ni de carré gris en balayant (captures) ; compteurs `B2L ZC late` et `pool stale` |
| G2 | Frontal AIR mis à jour (MIT) et outil de balayage | refus compté sur Mac avant et après ; symboles du Control Center |
| G3 | Rendre le GPU à SpringBoard, iconservicesagent, chronod, WidgetRenderer et PosterBoard ; retirer le repli CPU des icônes | icônes vivantes, symboles, formes correctes |
| G4 | Formats (RGB10A2, RG11B10, RGB9E5, XR), swizzle, état de rastérisation | lignes `refused` à zéro pour ces formats |
| G5 | Widgets : enregistrement des extensions (hors GPU) | plus de « Extension not found » |
| G6 | Performance : priorité du fil de fin de tâche, 4 surfaces d'affichage gardées, moins de passes, `JS_HEAD_NEXT`, L2 | `uiperf` avant et après, images par seconde mesurées |
| G7 | Robustesse du noyau (audit) | test hôte des arguments des sélecteurs, cycles d'ouverture et fermeture d'apps |

## 5. Mémoire et vitesse : reproduire HakiOS (décision du propriétaire, 2026-12-05)

Point de départ mesuré (0476–0477) :
- iconservicesagent tué par jetsam (raison 7) au-dessus de 384 Mo alors que le noyau ne lui compte que 130 à 180 Mo de
  tampons Mali. Ce compte additionne la taille d'adresses des tampons : le tas du tiler compte 128 Mo, mais seuls 16 Mo
  sont réels (`MALI_HEAP_BACKED`).
- Jetsam compte autre chose : chaque projection en espace utilisateur d'un descripteur IOKit charge sa taille entière au
  registre `iokit_mapped`, qui fait partie de l'empreinte (xnu `vm_map.c`, `task.c`). Une page projetée deux fois compte
  deux fois, et une projection garde ses pages après la libération du tampon.
- backboardd, par tranche de 10 s : ~430 tampons créés puis fermés. Fermer (0x09) prend 1,5 ms et attend la tâche GPU
  en cours sous le verrou global ; créer (0x42) prend 2 ms, jusqu'à 29 ms. Ensemble, ~15 % de son fil de rendu, et
  SpringBoard attend le même verrou.
- Une image du verre : 195 à 320 passes à ~230 µs, tâches une par une, L2 vidé avant et après chaque tâche.

Causes probables, de l'analyse du code (à confirmer par M0) :
1. Le cache de tampons de Mesa reste projeté (B1L-0306), jusqu'à 160 Mo par processus, et la purge du noyau saute les
   tampons projetés ; B1L-0185 projette chaque tampon recyclé pour l'effacer au CPU.
2. Le pool de textures du pilote (128 entrées, 320 Mo, `B2L_ML_POOL_BYTES`) est actif dans tous les processus, pas
   seulement backboardd, et ne vieillit qu'à la demande suivante.
3. Rien ne devient purgeable : `setPurgeableState:` répond toujours non volatile.
4. Une projection peut survivre à son tampon : le chemin « still in a job's hands: kept » efface l'entrée, et le
   `IOConnectUnmapMemory64` qui suit ne la trouve plus.

Ce que fait HakiOS (`drivers/iokit/BoardGPU.cpp`, `MiniIOSurface.cpp`), repris ici :
- tampons gardés **dans le noyau**, déprojetés du processus : 48 tampons / 160 Mo, ≥ 256 Ko, 60 s au plus, vidés
  toutes les 5 s, en entier sous 15 % de mémoire libre et avant tout refus d'allocation ;
- un tampon fermé encore utilisé par une tâche va sur une liste et est libéré plus tard, sans attendre ;
- surfaces de la taille de l'écran gardées (4) : créées en 0,2 ms au lieu de 3 ms ;
- équité : les processus autres que le serveur d'affichage n'ont qu'une tâche en avance (`gpu_fair_ms`) ;
- passes qui dessinent dans les mêmes cibles fusionnées (200 dessins : 591 µs au lieu de 8 576 µs) ;
- état de dessin répété omis, shaders compilés gardés sur disque.

Étapes (une étape = un build + un test, chaque gain mesuré avant d'être annoncé) :

| Étape | Contenu | Couche | Mesure |
|---|---|---|---|
| M0 | Empreinte réelle par client (`phys_footprint`, `iokit_mapped`, interne), tas compté à sa taille réelle | noyau | ligne `mali mem` |
| M1 | Fermeture différée : un tampon encore en tâche va sur une liste, libéré par le fil Mali ; plus d'attente sous le verrou ; projection gardée jusqu'à sa déprojection | noyau | temps de 0x09, mémoire stable |
| M2 | Tampons gardés dans le noyau à la HakiOS (≥ 256 Ko, 160 Mo, 60 s, vidés sous pression) | noyau | temps de 0x42 |
| M3 | Cache de Mesa déprojeté, plus d'effacement CPU (B1L-0185) ; pool et cache plafonnés à 32 Mo hors backboardd ; pool vieilli à chaque commit | Mesa + pilote (nouveau set) | empreinte d'iconservicesagent |
| M4 | Volatilité honorée (`setPurgeableState:` → `PANFROST_MADV_DONTNEED`) | pilote | empreinte au repos |
| M5 | Retrait de la limite à 384 Mo de B1L-0477 si M0–M4 suffisent | noyau | plus de raison 7 |
| V1 | Équité entre clients (une tâche en avance hors backboardd) | noyau | régularité des images |
| V2 | Fusion des passes dans scion, passes vides sautées, cibles recyclées en « don't care » | pilote | passes par image (`B2L LG`), GPU occupé |
| V3 | Deux emplacements de tâches (`JS_HEAD_NEXT`), vidage L2 seulement si nécessaire | noyau | `mali_trace`, temps GPU par image |
| V4 | Fréquence : vérifier `mali_gov` et le plafond 572 MHz, puis vote de bande passante mémoire | noyau | lignes `mali_gov` |
