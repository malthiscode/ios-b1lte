# B1L-0377 — USB étape 3 : journaux des programmes iOS (os_log) en direct sur le port série (set v168)

## But
Voir par USB, en direct, les journaux des programmes (os_log, NSLog), pas seulement ceux du noyau (demande du propriétaire : « l'idée est que tu puisses voir les logs des programmes depuis USB »).

## Ce qui a été établi
- libsystem_trace recopie chaque message os_log sur la sortie d'erreur du programme quand `OS_ACTIVITY_DT_MODE` est posée (méthode d'Xcode).
  - Testé sur macOS 26 : default, info, error et sous-systèmes sont recopiés, et les messages vont **toujours** à logd. NSLog aussi.
- Mais la variable n'est prise que si `_os_trace_allow_development_env_vars` répond oui. Cette fonction (iOS 23G90, cache : `____os_trace_allow_development_env_vars_block_invoke` à 0x1a953dc20) appelle `amfi_check_dyld_policy_self` (AMFI, appel 90) et teste l'octet 1 de la réponse, c'est-à-dire le bit 8 (« variables de développement »).
- Le noyau du port répondait ENOTSUP à l'appel 90 pour tout programme sans bibliothèque injectée. C'est pourquoi wifid, lancé avec cette variable depuis 0155, n'a jamais recopié que des lignes CoreData (stderr direct), jamais d'os_log.
- dyld (même appel) range le bit 8 à part (Security+0x19). Il n'en tire aucune variable DYLD_ : bits 0 à 7 inchangés, donc à 0 pour ces programmes, comme avant (un refus donne 0 à dyld).

## Changement
- `b2l_amfi_constraint.h` : appel 90 → 0x100 pour tout programme (et ajouté aux programmes injectés), selon `b2l_oslog_usb` :
  - 1 (défaut) : seulement si le Mac a le port série ouvert au démarrage du programme (aucun coût sans Mac) ;
  - 2 : toujours ;
  - 0 : jamais (comme avant).
- `b2l_exec_graphics_diag.h` : `OS_ACTIVITY_DT_MODE=YES` posée au lancement de chaque programme (si `b2l_oslog_usb` ≠ 0).
- `sys_generic.c` : toute écriture sur le descripteur 2 (write, writev et leurs variantes `_nocancel`), jusqu'à 1024 octets, va au pilote USB si le port est ouvert. Le crochet wifid existant est gardé.
- `redwood_dwc3.c` :
  - second anneau (256 Ko, verrou spin) de lignes `U NOM| …` ;
  - envoi après les lignes complètes du noyau, jamais de ligne coupée ;
  - perte comptée (`[usb: N bytes of program logs lost]`) ;
  - nouvelles commandes de console : `ps`, `kill PID [SIG]`, `pkill NOM [SIG]` (9 par défaut ; jamais le pid 0 ou 1). Un démon tué est relancé par launchd et recopie alors son os_log.
- `b2l_usb_stubs.c` : la ligne parasite « wifi: not on this phone » n'est plus écrite.

Sauvegardes : `.before-0377` pour chaque fichier.

## Test attendu
- Mac branché, port ouvert (`screen /dev/cu.usbmodem01 115200`, ou script).
- Ouvrir une app (ex. Réglages) : des lignes `U Preferences| …` arrivent.
- `pkill SpringBoard` : SpringBoard redémarre et ses lignes arrivent.

**Résultat : réussi.** Flash : SYSTEM-OK, BOOT `42b9307e…` relu (BOOT-OK). Sous iOS, après rebranchement du câble et ouverture de Réglages, 2 min enregistrées (`out/logs/0377-usb.txt`, outil `b1l-tools/usb-log.py`) : **687 lignes de 20 programmes**, dont Preferences (127), com.apple.Mobile… (220), modelmanagerd, progressd, softwareupdated. Lignes complètes, au format de libsystem_trace (`U Preferences| 2026-11-24 12:40:04.203068-0800 Preferences[361:4237] [client] …`). Aucune perte signalée.
