# UI perf : ce que coûte l'interface en usage normal (B2L Diag)

Demande du propriétaire : un test « ui perf » qui dessine l'interface comme si on utilisait le téléphone. Il journalise ce qui consomme et quels services sont appelés, pour guider des optimisations profondes du noyau, car l'interface reste loin de 60 i/s stables.

## Lancer
```
python3 -I ~/Developer/s10-port/b1l-tools/b2l-usb.py uiperf
```
- La commande tue B2L Diag puis déverrouille l'écran (un téléphone verrouillé refuse d'ouvrir une app).
- Elle ouvre ensuite `b2ldiag://uiperf` et envoie de vrais glissés pendant la phase « doigt » (`touch`, 140 ms, toutes les 0,6 s pendant 9 s).
- Tout le journal (app + noyau) est gardé dans `beyond2lte-ios/out/logs/uiperf-DATE.txt`.
- Depuis le téléphone : B2L Diag → « UI perf ». Le test fait aussi partie de `b2ldiag://all`, à la fin.

## Les phases (≈ 85 s)
| Phase | Ce qui se passe |
|---|---|
| repos | rien ne bouge (le coût de fond) |
| liste | 600 lignes (icône, titre, sous-titre) défilées à 2400 pt/s |
| réglages | liste groupée façon Réglages, 240 lignes : icône colorée, interrupteurs, valeurs |
| doigt | la même liste, glissée par de vrais touchers (chemin HID → backboardd → app) |
| navigation | une page poussée puis retirée toutes les 0,7 s |
| feuille | une feuille présentée puis fermée toutes les 0,9 s |
| ressorts | 16 cartes avec ombre, animées par ressorts |
| calculatrice | 20 boutons Liquid Glass (`glassButtonConfiguration`) et un écran en verre, un appui toutes les 0,1 s |
| pages verre | 6 pages calculatrice côte à côte (120 boutons en verre) qui défilent |
| saisie | un champ de texte, le clavier, un caractère toutes les 80 ms |

Chaque phase journalise quatre lignes `B2LDIAG UI perf | …` :
- **i/s, images manquées, pire image** : mesurés par le CADisplayLink de l'app, sur la base de 60 Hz.
- **cœurs %** : charge de chaque cœur (0-3 A55, 4-5 A75, 6-7 M4), via `host_processor_info`. Puis les ms-cœur occupées, la part des processus lus, et le **reste** : démons root, threads noyau et interruptions.
- **CPU** : les 10 processus qui ont le plus consommé (ms, % d'un cœur, commutations, appels système), via `proc_pidinfo`.
- **appelés** : les processus qui ont reçu le plus de messages Mach, c'est-à-dire les services appelés.

Limite : une app ne lit que les processus de son utilisateur (règle « même utilisateur » de `proc_pidinfo`), soit 198 sur 276. Les démons root sont dans le « reste ».

## Résultats du 2026-11-27 (noyau 0381, `uiperf-20261127-185043.txt`)
| Phase | i/s de l'app | backboardd | B2L Diag | reste | messages Mach reçus par backboardd |
|---|---|---|---|---|---|
| repos | 51,7 | 35 % | 16 % | 1,3 s | 6 400 |
| liste | 60,0 | 49 % | 32 % | 3,7 s | 28 800 |
| réglages | 56,5 | 61 % | 50 % | 4,4 s | 33 500 |
| doigt | 58,8 | 70 % | 49 % | 4,6 s | 27 400 |
| navigation | **32,2** (226 manquées) | 75 % | 49 % | 4,2 s | 36 700 |
| feuille | 56,2 | 41 % | 12 % | 2,7 s | 17 100 |
| ressorts | 60,1 | 47 % | 3 % | 2,2 s | 10 400 |
| calculatrice | 58,6 | **91 %** | 23 % | **7,3 s** | **133 000** |
| pages verre | 51,7 | **86 %** | 31 % | 5,9 s | **104 000** |
| saisie | 55,6 | 27 % | 28 % | 6,4 s | 9 500 |

(% d'un cœur ; le reste est en secondes-cœur sur la phase.)

### Ce qu'on en tire
1. **Les i/s de l'app mentent.** Le CADisplayLink de l'app tourne à 52-60 i/s, mais le noyau compte les images vraiment affichées (`B2L PROF: swaps`) :
   - ~38/s pendant la calculatrice ;
   - **~11/s** pendant les pages en verre ;
   - ~13/s pendant la saisie.

   L'app valide ses images à temps, puis c'est le compositeur (backboardd) qui n'arrive pas à les afficher. → Le test doit lire les swaps du noyau par phase. Il faut pour cela une sysctl dans le prochain noyau (voir plus bas).
2. **Le goulot est un seul thread : `com.apple.coreanimation.display` de backboardd.** Il tourne 61-70 % du temps, surtout sur un M4, et la moitié de ce temps se passe dans le noyau (B2L PROF T : 1 485 échantillons en espace utilisateur contre 1 226 dans le noyau, puis 1 495 contre 1 551). Les cœurs ne sont pas saturés : les M4 sont à 65-76 %, les A75 à 10-23 %, les A55 à 0-5 %. Ce n'est donc pas la puissance qui manque, mais ce thread sérialisé et ses passages dans le noyau.
3. **Le temps noyau de backboardd, ce sont des appels système** (classe d'exception 0x15 : 4 300-4 900 échantillons sur ~5 000). Par échantillons sur 10 s :
   - `mach_msg2` (trap 47) : **1 800-2 100**, soit ~40 %. Ce sont les appels IOKit (le pilote GPU passe par des messages Mach) et l'IPC ;
   - `workq_kernreturn` (368) : ~900 ;
   - `psynch_mutexdrop` / `psynch_mutexwait` (302/301) : 460-590 et 220-310. Les threads de backboardd se disputent des verrous ;
   - `madvise` (75) : ~240 ;
   - `sysctl` (202) : 136-209. **Anormal sur un chemin d'image** ;
   - `kevent_id` (375) : ~110 ;
   - `write_nocancel` (397) : ~100. **Des écritures** : peut-être le miroir os_log vers l'USB ou le journal système ;
   - `bsdthread_ctl` (478), `ulock_wait2` (544).
4. **Le volume.** Pendant la calculatrice, backboardd fait 34 000 appels système et envoie 26 500 messages Mach par seconde, soit environ 700 messages par image affichée. Pendant les pages en verre, c'est environ 1 900 messages par image.
5. **Les autres services ne comptent pas.** En dehors de l'app et de backboardd, tous les démons restent sous 1-3 % (searchd, audiomxd, MTLCompilerService au premier verre, kbd pendant la saisie). Le problème est le chemin de rendu, pas un démon en arrière-plan.
6. **Le « reste » monte à 7,3 s-cœur en 10 s** pendant la calculatrice, soit ~73 % d'un cœur hors des processus lisibles. Ce sont probablement les threads noyau du pilote Mali et les interruptions.

### Pistes noyau, par ordre de gain attendu
1. **Le coût de chaque `mach_msg2` / appel IOKit** de backboardd vers le pilote GPU : réduire le nombre d'appels par image, ou alléger le chemin noyau de chaque appel. Les échantillons `B2L PROF KPC/KSTK` du même journal disent où.
2. **`sysctl` et `write_nocancel` dans backboardd** : trouver qui les appelle à chaque image (les `B2L PROF WAIT/CPU` donnent les pc). Si c'est notre miroir os_log vers l'USB (`b2l_oslog_usb`) ou le journal système, le couper pendant les mesures.
3. **Verrous `psynch`** : la contention entre threads de backboardd.
4. **Le reste noyau** (pilote Mali, interruptions) : à mesurer avec une commande console `top` qui lirait tous les processus, root compris, et kernel_task.

## Depuis 0382 : les images vraiment affichées
La ligne de chaque phase donne `écran X i/s, app Y i/s`. L'écran vient de la sysctl `kern.redwood.b2l_fb_swaps`. Premiers chiffres : listes 54-60, feuille 35, calculatrice **17**, pages verre **9** (voir [build-b1l-0382.md](build-b1l-0382.md)).

## Depuis 0383 : qui appelle quoi (voir [build-b1l-0383.md](build-b1l-0383.md))
Presque tout le temps noyau de backboardd vient de **notre pilote Metal**, pas d'iOS.

### Corrections proposées (par gain et par risque)
1. **`b2l_note_pass` (libhakiosmetal, B1L-0135)** : l'éteindre, sauf le compteur `B2L LG`. Il coûte à chaque dessin un `snprintf`, des appels Objective-C, jusqu'à 256 `strcmp`, et ~2 000 `write` par seconde. Correction triviale, sans risque.
2. **`b2l_chain_failures` (Mesa `pan_jm.c`, B1L-0093)** : ne relire le tableau des échecs qu'au plus toutes les 100 ms, avec la MIB gardée. Ça supprime ~6 000 `sysctl` par seconde du fil d'affichage. Les échecs GPU seront dits avec au plus 100 ms de retard.
3. **Les tableaux alloués à chaque lot** (`bo_handles`, nettoyage des lots) : les garder d'un lot à l'autre. Ça supprime ~2 500 `madvise` par seconde.
4. **WAIT_BO à délai 0** (~6 000 allers-retours IOKit par seconde, 18 µs chacun) : y répondre dans la bibliothèque quand le dernier travail qui a touché le tampon est fini. Il faut pour cela que le noyau donne le numéro du dernier travail terminé, par exemple dans les réponses de SUBMIT et WAIT_BO. Changement noyau (HakiosMali) et Mesa.
5. **SUBMIT à 32 µs** : profiler son chemin noyau (`B2L PROF KPC`), et peut-être envoyer la chaîne sommets/tuiles et la chaîne fragments en un seul appel.
6. **Le fond du problème** : ~160 lots GPU et ~3 000 dessins par image pour du verre (les chaînes de flou). C'est le travail le plus long : grouper les lots dans Mesa.

Les corrections 1 à 3 ne touchent que les bibliothèques du pilote Metal. Elles demandent un nouveau set (v169 : renommer `b2l-metal-vN` et `B2LMetalvN`, sinon l'ancien reste chargé) et un flash SYSTEM.

## Depuis 0384 : le pilote ne gaspille plus, le verre est limité par le GPU (voir [build-b1l-0384.md](build-b1l-0384.md))
Les corrections 1 à 3 ont retiré 84 % des appels système de backboardd, mais l'écran affiche autant d'images : calculatrice 17,6 i/s, pages verre 9,6 i/s.
- **Le GPU est le mur.** Le verre demande ~195 passes de rendu par image (calculatrice) et ~320 (pages en verre). Une passe coûte ~230 µs de GPU à 650 MHz, soit 45 à 62 ms par image.
- **Le noyau laisse le GPU attendre 21 à 35 % du temps.** `b2l_mali_core.c` fait une tâche à la fois, sans l'interruption du GPU, ce qui laisse ~31 à 56 µs de trou par tâche.
- **Le fil display** de backboardd (44-60 %) attend le reste du temps la fin de l'image précédente.

### Suites proposées
1. **Mesurer les trous** (noyau seul, flash BOOT) : la ligne `mali: GPU busy` dirait en plus, pour chaque trou entre deux tâches, si la file était vide (backboardd n'avait rien envoyé) ou pleine (latence du noyau). C'est sans risque, et ça dit laquelle des corrections 2 et 3 paie.
2. **Fin de tâche par interruption, et tâche suivante préparée** (noyau) : utiliser l'interruption « job » du GPU (SPI 282) au lieu des lectures en boucle, et placer la tâche suivante du même slot dans `JS_HEAD_NEXT` pendant que la courante tourne. Gain attendu : jusqu'aux 21-35 % de trous, soit calculatrice ~17 → ~21 i/s.
3. **Moins de passes par image** (libhakiosmetal / Mesa) : compter les passes par taille de cible, actions de chargement et de rangement, puis fusionner ou sauter les passes vides ou redondantes. C'est le seul levier qui peut approcher 60 i/s dans le verre, et le plus long.
4. **Réduction des vidages de cache** (noyau) : chaque tâche vide et invalide le cache L2 du GPU au début ET à la fin (`JS_CONFIG`). Le mécanisme « flush reduction » de Mali saute le vidage de début quand rien n'a été écrit depuis le précédent. Le gain reste inconnu, et le risque est un mauvais rendu si c'est mal fait.

## Depuis 0385 : ni la boucle ni le réveil du noyau ne freinent (voir [build-b1l-0385.md](build-b1l-0385.md))
- Les trous du GPU dans le verre, c'est backboardd qui n'a encore rien envoyé : ~1 s sur 5. Le noyau ne coûte que ~4 µs par tâche.
- La fin de tâche par interruption (`kern.hakios.mali_irq`) marche, mais seule elle est plus lente (+45 µs par tâche). Avec la boucle d'abord, elle ne change rien. Elle reste éteinte.
- **Prochaine étape utile : moins de passes par image** (suite 3 ci-dessus). Les suites 1 et 2 sont faites, la 4 reste possible.

## Suites possibles
- Une commande console `top [S]` : CPU, messages et appels par processus, root et noyau compris.

## Fichiers
- `b1l-tools/diag-app/main.m` : `PerfSnap`, `perf_report`, `PerfListController`, `PerfSettingsController`, `glass_page`, `UIPerfController` ; URL `b2ldiag://uiperf`. Sauvegardes : `main.m.before-uiperf` et `build.sh.before-uiperf` (CoreGraphics ajouté).
- `b1l-tools/b2l-usb.py` : mode `uiperf` (sauvegarde `.before-uiperf`).
- Corrigé au passage dans B2L Diag :
  - une URL qui lance l'app arrivait avant que la liste soit construite, d'où un plantage (bloc nil, adresse 0x10) ;
  - la même URL était traitée deux fois : le chemin « options de lancement » est retiré, `application:openURL:` suffit.
