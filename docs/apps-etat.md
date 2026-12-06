# État des apps iOS (tests du propriétaire, 2026-12-06, build 0488)

Les causes viennent des rapports `.ips` du téléphone (`/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.osanalytics/DiagnosticReports`) et du journal USB.

| App | Ce que voit le propriétaire | Cause trouvée | Suite |
|---|---|---|---|
| Téléphone | s'ouvre, affiche | — | — |
| Messages | aucune réaction | `MessagesBlastDoorService` s'arrête au démarrage, toutes les ~10 s : « BlastDoor/Sandbox.swift:62: Fatal error: BlastDoor cannot run unsandboxed ». Notre politique Sandbox répondait « pas de bac à sable » à `sandbox_check(pid, NULL, 0)` (op 2). | 0489 : répond « sandboxé » à cette seule question, pour les services BlastDoor. À tester. |
| Calendrier | plante sur « + » | Fil principal bloqué 5 s sur un XPC synchrone vers `calaccessd` (`-[EKEventStore timeToLeaveLocationAuthorizationStatus]`), donc tué par le chien de garde (0x8BADF00D). En 0488, `calaccessd` coupe la connexion (« XPC connection interrupted »). | 0489 : la ligne `B2L EXIT` dira comment `calaccessd` meurt. |
| Musique | plante | « MusicKitInternal/MusicDownloadedSongCatalogStore.swift:51: Fatal error: Underlying media library nil is not a MusicKit_SoftLinking_MPMediaLibrary » : pas de médiathèque (`MPMediaLibrary`). | à creuser (medialibraryd). |
| Fichiers | Parcourir et Partagés vides, plante dans Récents | `fileproviderd` abandonne dans `-[FPDDomain volume]` (volume nil). `+[FPDVolume volumeRoleForStatFS:]` demande `APFSVolumeRole` sur `f_mntfromname`, or notre racine est en HFS (`rd=b2l-userdata`). Fichiers fait ensuite une assertion Swift dans `provideContainerController`. | rôle APFS à simuler pour `fileproviderd`, ou racine APFS. |
| Notes | le dessin au stylo ne s'affiche pas | rendu PencilKit (Metal), pas encore étudié | — |
| Bourse | charge à l'infini | pas encore étudié | — |
| Localiser | plante | rapport à relever | — |
| Maison | tout blanc | — | — |
| Podcasts | plante | dyld : « security policy does not allow @ path expansion » pour `@rpath/PodcastsPlaybackUI.framework` (le fichier est présent). Pendant une capture USB, notre réponse AMFI à dyld ne contenait que le bit 8 (variables de développement), sans `AT_PATH`. Toute app qui charge ses propres frameworks par `@rpath` mourait donc au lancement, mais seulement pendant les captures. | 0490 : bit 0 (`AT_PATH`) ajouté à cette réponse. À retester (Localiser, Livres, Forme, iTunes Store ont peut-être la même cause). |
| Livres | plante | rapport à relever | — |
| Forme | écran noir | — | — |
| Aperçu | marche mal | — | — |
| iTunes Store | écran noir | — | — |
| Plans | interface là, rien ne charge | — | — |
| Dictaphone | pas de micro, plante | Plantage : le test Metal injecté (`libb2l-metal-app.dylib`, B1L-0242) appelait `waitUntilCompleted` avec un périphérique Mesa nul, d'où `rwa_finish` qui lit l'adresse 0x8 (SIGSEGV). Micro : l'entrée audio n'est pas faite. | 0490 : injection coupée par défaut (`b2l_metal_app=1` pour la remettre). Garde « périphérique nul » dans `waitUntilCompleted` : à faire au prochain set Metal. Micro : à faire. |
| Safari | marche, rendu au CPU | demande : rendu au GPU | — |

## Processus qui coûtent du CPU (journal 0488)
- `wifip2pd`, `watchdogd`, `fairplayd.H2` relancés 169 fois chacun (~ toutes les 10 s). `wifip2pd` : « Sandbox check failed with error: No such process ». La cause des deux autres reste à lire dans les lignes `B2L EXIT` (0489).
- Gros cœurs à 70–77 °C, bridés à 1,46 GHz.
- backboardd : contention sur le verrou des workqueues GCD du noyau (`workq_unpark_continue`, `workq_park_and_unlock`).
- Le copiage des os_log vers le Mac (`OS_ACTIVITY_DT_MODE`) ne vaut que pour les programmes démarrés port ouvert. Il gonfle nos mesures, pas l'usage sans câble.

## CPU (0490)
- Au repos (0489, 33 s mesurées avec `top`), tout le téléphone n'utilise que 2 % des 8 cœurs. `kernel_task` représente 16 % d'un cœur et backboardd 3 %.
- Dans `kernel_task`, le profileur `b2l_prof` (B1L-0113) tournait toujours. Toutes les 2 ms, il prenait le verrou de la tâche backboardd et recopiait jusqu'à 8 cadres de pile de chacun de ses fils. 0490 l'éteint par défaut (boot-arg `b2l_prof=1` pour le rallumer). Gain à mesurer avec `top` après le flash.
- `top` donne maintenant aussi les 12 fils de `kernel_task` qui coûtent le plus (lignes `usb: ktop`, adresse de continuation non glissée, à lire dans le dSYM).
- Relances (lignes `B2L EXIT`) : `xpcproxy` statut 78 (64 fois et plus), `wifip2pd` statut 1, `fairplayd.H2` et `watchdogd` statut 0 (fin normale à la demande). La ligne `B2L SPAWNFAIL` de 0490 dira quel service `xpcproxy` ne peut pas lancer.
- La valeur `mhz=26` de la ligne `B2L PWR` est fausse : `CMU_G3D` n'est pas mappé sur le 9820. Le GPU est réglé à 650 MHz par l'ACPM (`B2L GPU DVFS: request 650000 kHz ret=0`).
- Mesure 0490 (flashé), 33 s au repos peu après le démarrage : `kernel_task` est à 10 % d'un cœur (16 % en 0489). Le reste vient presque tout du fil « thread call kernel-high » (9 %) : c'est le relevé de la console USB (`tick`, `redwood_dwc3.c`), toutes les 2 ms tant que le journal sort par le câble. Sans câble, il passe à 20 ms (écran allumé) ou 250 ms. La mesure gonfle donc ce poste.
- `top` compte aussi les fils `idle #N` de `kernel_task` (cœurs au repos) : ils ne sont pas du travail.
- `parsecd` a pris 55 % d'un cœur pendant 30 s juste après le démarrage, puis a disparu de la mesure suivante.
