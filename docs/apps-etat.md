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
| Podcasts | plante | rapport à relever | — |
| Livres | plante | rapport à relever | — |
| Forme | écran noir | — | — |
| Aperçu | marche mal | — | — |
| iTunes Store | écran noir | — | — |
| Plans | interface là, rien ne charge | — | — |
| Dictaphone | pas de micro | entrée audio pas faite | — |
| Safari | marche, rendu au CPU | demande : rendu au GPU | — |

## Processus qui coûtent du CPU (journal 0488)
- `wifip2pd`, `watchdogd`, `fairplayd.H2` relancés 169 fois chacun (~ toutes les 10 s). `wifip2pd` : « Sandbox check failed with error: No such process ». La cause des deux autres reste à lire dans les lignes `B2L EXIT` (0489).
- Gros cœurs à 70–77 °C, bridés à 1,46 GHz.
- backboardd : contention sur le verrou des workqueues GCD du noyau (`workq_unpark_continue`, `workq_park_and_unlock`).
- Le copiage des os_log vers le Mac (`OS_ACTIVITY_DT_MODE`) ne vaut que pour les programmes démarrés port ouvert. Il gonfle nos mesures, pas l'usage sans câble.
