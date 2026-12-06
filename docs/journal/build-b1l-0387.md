# B1L-0387 — M5 : racine macOS dans USERDATA + noyau macOS 8 Gio (2026-11-28)

- USERDATA (sda34) : image `macos27-root.sparseimage` (HFSX B2LMACROOT, 64 Gio) écrite de 64 à 128 Gio, en 6530 s (~10,5 Mo/s).
  Volume iOS vérifié avant : 0x800000 blocs × 4096 = 32 Gio, donc rien d'iOS n'a été touché.
- Relecture sur le téléphone : sha256 `8a81cd2cba2768afeed3f363b5ab359c07568400bc11ddeff4aff48d9c8f1d9b` = image (codesign-off).
- BOOT : `b1l-build.sh 0387 b2l-metal-v169 --no-libs --no-kernel --macos-kernel=…/kernel.development.b2l`
  (noyau macOS sha `e57e8cdc…`, région partagée 8 Gio). boot.img `ef8f660a…`, SYSTEM-OK, BOOT-OK.
- Reste : M6, choisir « Boot macOS » dans le menu et suivre le journal USB.

## M6 essai 1 (0387) → B1L-0388
- macOS choisi dans le menu : écran figé après `ENTER C` (start.s), aucun marqueur de arm_init.
- Cause : PLATFORM=MacOSX lie le noyau à 0xfffffe0007004000 (ARM_LARGE_MEMORY) ; les tables d'amorçage B2L (4 Kio) ne couvrent que 0xfffffff0….
- Correctif `makedefs/MakeInc.def` (sauvegarde `.before-0388`) : pas d'ARM_LARGE_MEMORY pour CURRENT_MACHINE_CONFIG=B2L → lien 0xfffffff007004000.
- Noyau macOS recompilé en entier, sha `53ba0826…` ; 0388 : BOOT `868eceda…`, BOOT-OK, SYSTEM-OK.

## M6 essai 2 (0388) → B1L-0389
- Panic `kmem_range_init: vm_map_store_lookup_hole() failing for claim` : ZONE_MAP_VA_SIZE MacOSX = 128 Gio, trop pour l'espace noyau B2L.
- `osfmk/kern/zalloc.c` (`.before-0389`) : la branche MacOSX exclut B2L → valeurs iOS/B2L (zones 8 Gio, VA 16 Gio). Noyau `05d48c40…`.

## M6 essai 3 (0389) → B1L-0390 (diagnostic)
- Même panic kmem_range_init : la zone map n'était pas (seule) en cause. Écran B2L n'affiche que le format, pas le nom.
- `osfmk/vm/vm_kern.c` (`.before-0390`) : sous B2L && macOS, printf de chaque réservation (nom, taille, trou) avant le test.

## 0390 → 0391/0392 (diagnostic)
- 0390 : les printf ne se voient pas (l'écran de panic efface tout).
- 0391 : erreur de compilation (panic() veut un format littéral) ; flashé quand même avec le noyau 0390 → à ignorer.
- Noyau prêt pour 0392 : la réservation fautive passe par b2l_early_fault → ligne « <nom> » puis
  « B2L FAULT: pc=taille lr=trou esr=nb réservations far=indice ». Pas encore flashé (téléphone pas en TWRP).
- Vidéo de l'essai : réservation `compressor` 0xd8e6d4000 (54 Gio = 8×RAM, règle macOS) > trou 0xa1f510000 (40 Gio).
  `bsd_pageable` passait. Correctif `vm_compressor.c` (`.before-0392`) : sous B2L, pool ≤ 2×RAM. Flashé en 0392.

## 0392 : deux essais, deux pannes → B1L-0393 (diagnostic)
- Essai A : launchd démarre, dyld « no dyld cache » pour libSystem.
- Essai B : panic `write_pte_fast: PTE write is unaligned` (pmap_enter_options_internal). Pages VM 16 Kio sur matériel 4 Kio
  (PAGE_RATIO 4, comme iOS) : une adresse alignée 4 Kio mais pas 16 Kio arrive dans pmap_enter.
- `pmap.c` (`.before-0393`) : sous B2L && macOS, ligne B2L FAULT « PMAP ENTER » avec pc=v, lr=appelant (non glissé), esr=pa, far=pmap.

## 0393 → B1L-0394 : SIP
- 0393 : de nouveau « no dyld cache » (pas de PTE). Le coredump montre la région partagée 0x180000000→0x380000000 vide.
- Cause probable : `vm_unix.c` (CONFIG_CSR, macOS) refuse un cache sans SF_RESTRICTED quand SIP est actif ; sans politique de démarrage,
  csr_config = 0 (SIP complet). Correctif `kern_csr.c` (`.before-0394`) : sous B2L, équivalent « csrutil disable » + racine non scellée.
- Observation du propriétaire : macOS lancé juste après TWRP → va jusqu'à dyld ; lancé après un démarrage iOS (sans TWRP) → panic
  « PTE write is unaligned » tôt. Restes de RAM d'iOS : le noyau suppose une mémoire nulle quelque part. Bug à part, contourné en passant par TWRP.
- 0394 : pas de panic, des « B2L TRAP » défilent (à lire sur photo).

## B1L-0395 : macOS par défaut (réglable) + plus de coredump
- Journaux macOS relus depuis TWRP (comparaison par blocs de 16 Mio, 350 modifiés, copie fantôme `shadow.img`) : rien d'utile,
  launchd meurt avant logd ; `core.1` (2 Mio) ne contient pas la raison.
- `kern_core.c` (`.before-0395`) : do_coredump = 0 sous B2L && macOS → le panic « INIT REASON » arrive tout de suite.
- **OS par défaut** : champ cmdline de l'en-tête Android de BOOT, `b2l_default_os=macos|ios`.
  Réglage : `b1l-build.sh … --default-os=macos|ios` (→ `package-boot.py --default-os`, noté dans manifest.json).
  Chargeur : `B2lBootDefaultMacos()` (BootPayload.c) ; le compte à rebours lance macOS et le curseur est sur macOS.
  Toute erreur de lecture → iOS. Test `tests/boot_menu_test.c` complété, `scripts/test-loader.sh` OK.
  Sauvegardes `.before-0395` (BootPayload.c/.h, BootMenu.c/.h, BootMenuEfi.c, package-boot.py, b1l-build.sh, XnuLoader.efi embarqué).
- BOOT `c638c26a…`, BOOT-OK, default_os=macos.

## B1L-0396 : vraie cause de « PTE write is unaligned »
- Diagnostic 0393 : v=0xfffe0d000, appelant commpage_populate → pmap_create_commpages. La commpage texte (CONFIG_ARM_PFZ,
  macOS) est placée à un indice de feuille 4 Kio tiré au hasard ; 3 fois sur 4 il n'est pas aligné 16 Kio → panic.
  Ce n'était donc PAS la RAM laissée par iOS (le hasard expliquait l'effet aléatoire).
- `pmap.c` (`.before-0396`) : sous B2L, indice arrondi au multiple de PAGE_RATIO. Flashé avec --default-os=macos.

## 0396 : journal persistant SYSTEM (pull-b2l-log.py, B2L_BOARD=beyond1lte) — copie dans macos-root-26B123/syslog-0396.txt
- Noyau OK : racine HFS USERDATA montée (journal rejoué), launchd chargé, signature contournée, PAC émulé.
- libignition : `preboot: failed to lookup preboot: 25` → `ignition boot failed: 25` (ENOTTY). Il cherche le volume
  Preboot d'un groupe APFS ; notre racine est un HFS seul, sans volume group uuid.
- Puis dyld : `check_np(): -1, errno 12` (pas de région partagée encore), launchd s'arrête sur brk (ec=0x3c),
  `B2L EXIT: launchd[1] status=0x5 exception=6` → panic initproc.
- Aussi vu : `B2L PERSONA: initialization error=22` (non bloquant ?).
- Piste suivante (non faite) : faire réussir l'étape preboot de libignition (comme guacamole ?) ou lui fournir un Preboot.

## B1L-0397 : ignition_level=0
- dyld macOS lit la boot-arg `ignition_level` (chaînes « ignition disabled », « ignition_halt_after »). 0 = pas d'étape
  Preboot/cryptex ; nos cryptex sont déjà copiés dans /System/Volumes/Preboot/Cryptexes de la racine.
- guacamole (dépôt public) : racine HFS aussi, aucun patch ignition ; ses notes citent une fois `ignition_level=1` (non confirmé).
- `XnuLoader.c` (`.before-0397`) : ajouté aux options macOS. EFI + FD refaits, 0397 BOOT-OK, macOS par défaut.

## 0397 (journal SYSTEM, syslog-0397.txt) → B1L-0398
- `ignition level : 0x0` pris : chaque étape « ignition level insufficient », plus d'erreur 25. Cache dyld mappé
  (« dyld cache mapped system-wide »), PAC émulé, pilote GPU démarré.
- launchd s'arrête ensuite sur `brk` (ec=0x3c esr=0xf2000001, pc=0x18c24f2e4 dans le cache) : arrêt volontaire d'une
  bibliothèque (trap Swift/abort). Pas encore identifiée : il manque le glissement du cache.
- Les pilotes (GPU, etc.) ne sont pas la cause d'après le journal ; non désactivés.
- `vm_shared_region.c` (`.before-0398`) : sous B2L && macOS, printf « B2L SR: shared cache slide=… base=… ».

## 0398 → B1L-0399
- 0398 : pas de ligne « B2L SR » (le glissement passe par un autre chemin). launchd : exception 6 (brk), pc=0x194e9b2e4
  (0397 : 0x18c24f2e4 ; même reste 0x32e4 modulo 16 Kio → même instruction, glissement différent).
- `exception.c` (`.before-0399`) : sous B2L && macOS, « B2L EXC: pid … pc … lr … x0 … slide … base … » au moment de l'exception.

## Résultat 0399

- `B2L EXC: pid 1 exc 6 pc 0x18745f2e4 lr 0x18742c124 x0 0x1`. La valeur du décalage est coupée dans le journal, mais elle se déduit : 0x55a0000.
- L'adresse non décalée est 0x181ebf2e4, dans `libsystem_malloc.dylib` (+0x462e4). L'instruction est `brk #1`, avec le message « BUG IN LIBMALLOC: pointer range initial reservation failed » et le code kr=1 (KERN_INVALID_ADDRESS).
- Conclusion : le malloc de macOS (xzone) n'arrive pas à réserver sa grande plage d'adresses. L'espace utilisateur que donne le noyau B2L est sans doute trop petit, ou la plage est refusée (map ranges).

## 0399 → B1L-0400

- La fonction `vm_map_range_offmask` (dans `osfmk/vm/vm_map.c`) prend désormais le chemin iOS sous B2L : elle renvoie 0. Les plages utilisateur de macOS (le tas placé vers 97 To) sont donc désactivées, puisque l'espace utilisateur ne fait que 63 Go. Sur ce téléphone, iOS fonctionne déjà de cette façon.
- La sauvegarde est `vm_map.c.before-0400`. Build et flash OK (BOOT-OK), avec macOS par défaut.

## 0400 → B1L-0401

- 0400 donne le même `brk`, mais dans libmalloc l'arrêt ne venait pas des plages du noyau : xzone malloc fait un `mach_vm_map` FIXE de 24 Gio à 0x71_8000_0000 + n×32 Mio (entre ~454 et ~488 Gio). L'espace utilisateur B2L s'arrêtait à 63 Go (et la carte par défaut à environ 15,5 Go).
- `vm_param.h` : sous B2L macOS, `MACH_VM_MAX_ADDRESS_RAW = 0x7FFFFFC000`, soit tout l'espace de 39 bits (T0SZ 25).
- `pmap.c` : `ARM_PMAP_MAX_OFFSET_DEVICE` renvoie `MACH_VM_MAX_ADDRESS` sous B2L macOS. La vérification `static_assert` sur la commpage avec des pages de 4 Ko est remplacée par une autre : le bloc L1 [63G,64G) doit être exactement la région réservée « commpage nesting ».
- Guacamole n'a pas eu ce problème : le Snapdragon 855 tourne en pages de 16 Ko, avec l'espace normal de macOS (47 bits).
- Sauvegardes `.before-0401`. Le correctif de 0400 est conservé.

## 0401 → B1L-0402

- 0401 : **launchd démarre**. Il passe les tâches de démarrage (montage, swap, FIPS réussi), puis `init_featureflags` (pid 14) fait un abort (signal 6). C'est une tâche critique, donc le noyau panique. Le journal persistant s'arrête avant (il n'a pas eu le temps d'être écrit).
- 0402 (diagnostic) : dans `sys_generic.c`, sous macOS, le stderr des processus de pid 2 à 63 est recopié dans la console (par le même chemin que pour wifid). Sauvegarde `.before-0402`.

## 0402 → B1L-0403

- 0402 : la panique `init_featureflags[14]` (signal 6) revient. Les vidéos du propriétaire le montrent juste après « init_featureflags Doing boot task », sans aucune ligne stderr : l'abort se fait sans message.
- 0403 (diagnostic) : dans `__pthread_kill` (kern_sig.c), quand un processus de pid < 64 reçoit SIGABRT, `b2l_user_bt` (exception.c) affiche `B2L UBT abort:` avec pc, lr, le décalage du cache et 12 adresses de retour (chaîne des frame pointers). Sauvegardes `.before-0403`.

## 0403 → B1L-0404

- 0403 : aucune ligne `B2L UBT`. Le SIGABRT ne passe donc pas par `__pthread_kill`.
- 0404 (diagnostic) : au début de `psignal_internal`, tout SIGABRT envoyé à un processus de pid < 64 affiche `B2L SIGABRT: to … from …`, puis la chaîne d'appels (`B2L UBT sig`) du processus qui l'envoie.

## 0404 → B1L-0405

- 0404 : aucune ligne `B2L SIGABRT` ; aucun signal n'est délivré par `psignal_internal`. Le processus est donc terminé directement avec le motif signal 6 (par exemple via `abort_with_payload`).
- 0405 (diagnostic) : au début de `exit_with_reason` (kern_exit.c), pour un pid de 2 à 63 qui sort sur un signal, le noyau affiche `B2L EXITR: … rv … ns … code … by pid …`, puis `B2L UBT exit` si c'est le processus lui-même. Sauvegarde `.before-0405`.

## 0405 → B1L-0406

- 0405 : les lignes de diagnostic sont bien dans le noyau, mais elles sont perdues : l'écran de panique efface la console, et le journal persistant ne contient pas les dernières secondes.
- 0406 : `b2l_diag_line` (b2l_early.c) garde le dernier diagnostic (EXITR, puis pc/lr/décalage et chaîne d'appels de l'utilisateur), et l'écran de panique l'affiche sous `B2L INIT REASON` sous la forme `B2L DIAG: …`. Sauvegardes `.before-0406`.

## 0406 → B1L-0407

- La ligne `B2L DIAG` de 0406 a donné la chaîne d'appels (décalage du cache 0x1d698000) : abort ← CarbonCore +0xec6f0 (fonction d'erreur fatale) ← CarbonCore +0x1906c. Le message est « FileIDTree: volume for device id 0x%x already exists » ; l'appel vient de `FSNodeServer_PreWarmVolumeCache` (CarbonCore +0x46590), lancé par un dispatch_once.
- Cause : cette fonction fait `statfs("/")` puis `statfs("/System/Volumes/Preboot/")`. Sur un vrai Mac, Preboot est un volume APFS séparé. Chez nous c'est un simple dossier (avec Cryptexes) du volume racine HFS, donc il a le même numéro de périphérique, et c'est l'abort.
- 0407 : `statfs`/`statfs64` (vfs_syscalls.c) renvoient ENOENT pour exactement `/System/Volumes/Preboot` (avec ou sans `/` final) sous B2L macOS. Les autres accès au dossier ne changent pas. Sauvegarde `.before-0407`.

## 0407 → B1L-0408

- 0407 : `init_featureflags` passe. C'est maintenant **launchd** (pid 1) qui fait un abort. Chaîne (décalage 0x1679c000) : abort ← libsystem_darwin +0x6f20 (`os_lockdown_mode_enabled_block_invoke`, `lockdown_mode.c`, assertion « "error" ») ← dispatch_once. Cause : `sysctlbyname("security.mac.lockdown_mode_state_public")` échoue, car xnu-12377 n'a que `lockdown_mode_state`.
- 0408 : ajout de l'alias en lecture seule `security.mac.lockdown_mode_state_public` (même variable, 0) sous B2L. Sauvegarde `lockdown_mode.c.before-0408`.
- Remarque : la ligne DIAG commençait aussi par « EXITR pid 24 rv 1 » (un autre processus sorti avant, pas encore identifié).

## Résultat 0408 : macOS tourne

- **Plus aucune panique.** Le journal va jusqu'à 150 s. Environ 70 démons ont démarré : configd, logd, notifyd, securityd, opendirectoryd, diskarbitrationd, powerd, thermalmonitord, mds, fseventsd, launchservicesd, usermanagerd, etc. Le toucher et les boutons arrivent au noyau (`B2L HID`).
- La boucle visible à l'écran : launchd relance `dasd` (via xpcproxy) toutes les ~10 s, et le filtre iOS `b2l_block_daemons` le refuse à chaque fois (« not needed to draw »). C'est sans danger.
- Les EXITR des pid 4, 7, 18 et 24 (launchd, rv 1) sont les sous-processus de tâches de démarrage de launchd : normal.
- **Ni WindowServer ni loginwindow ne sont lancés**, d'où l'absence d'image. loginwindow est un LaunchDaemon `MultipleInstances` (« console ») que launchd ne démarre qu'à l'ouverture de la session console. À étudier.

## Enquête loginwindow (après 0408)

- 12 morceaux rapatriés (vérifiés) dans shadow.img ; phone2.sha = état actuel.
- `launchd.log` : le démarrage va jusqu'au bout (« exiting bootstrap mode », « exiting ondemand mode »), mais loginwindow (LaunchDaemon `MultipleInstances`) n'est jamais lancé. `/private/var/db/diagnostics` est vide : logd n'a rien écrit sur le disque.
- C'est `logind` (/System/Library/CoreServices/logind, SessionManager) qui ouvre la session console et lance loginwindow. Il tourne (pid 91), mais un `pkill logind` (signal 9) par USB n'a pas eu d'effet.
- Le lien USB marche sous macOS (/dev/cu.usbmodem01, `ps`, `pkill`), mais aucune ligne `U NOM|` n'arrive : le transfert d'os_log du port iOS (OS_ACTIVITY_DT_MODE + AMFI appel 90) ne fonctionne pas encore sous macOS.
- `ps` montre 11 `xpcproxy` bloqués et un processus `Installer` en marche.

## Builds 0409–0416 : démons bloqués, loginwindow, WindowServer

- **0409–0412** : commande USB `wchan PID` (b2l_task_wchan dans thread.c, redwood_dwc3.c). notifyd, configd et logind sont bloqués dans `task_wait_to_return` (état 0x9).
- **0413** : `rwflags` dans wchan (0x7 : l'attente finale n'est jamais levée). Journal `B2L RETWAIT` : le posix_spawn SETEXEC de xpcproxy rend EACCES après le point de non-retour.
- **0414** : journal `B2L SIGFAIL` dans process_signature. Raison : ns 9 code 9 = EXEC_EXIT_REASON_TASKGATED_OTHER. Les binaires n'ont pas CS_SIGNED (notre AMFI ne donne que CS_PLATFORM_BINARY), donc le noyau appelle taskgated, et cet appel échoue.
- **0415** : sous B2L, quand `b2l_amfi_active()`, on saute la voie taskgated (kern_exec.c). Résultat : 113 processus, WindowServer et loginwindow lancés, os_log visible par USB.
- **loginwindow** : il lui manquait `/usr/lib/libLaunchServicesSupport.dylib`, présent seulement dans le cryptex OS, que dyld ne consulte pas. Correctif : 32 fichiers du cryptex absents de la racine ont été copiés à leur place (liste dans macos-root-26B123/cryptex-missing.txt). Il a fallu 12 blocs de 16 Mio écrits dans USERDATA, avec l'accord du propriétaire. loginwindow reste vivant depuis.
- **0416** : EXITR et stderr étendus à WindowServer. WindowServer fait `exit(1)` dans SkyLight `open_event_driver`, avec le message « Cannot open the HID and display/cursor system. ». Notre noyau n'a pas de service `IOHIDSystem` (IOResources/IOHIDSystem), le pilote d'événements hérité de macOS.

## Builds 0417–0420 : IOHIDSystem, affichage, lsd (arrêt du 2026-11-28)

- **0417** : `iokit/Kernel/arm/hid/B2LHIDSystem.cpp`, repris de SweetHIDSystem d'ios-guacamole (patches 0006 et 0008). Le doigt 0 du tactile S10 déplace le curseur dans EvGlobals. Depuis, WindowServer reste vivant.
- **0418** : guacamole 0007 (`IOSurfaceRoot`) et 0009 (classe de base `IOAccelerator`) ajoutés. Les deux sont publiés.
- **lsd** se tue lui-même (SIGKILL de lsd vers lsd), depuis un gestionnaire XPC (CoreFoundation → libxpc → libdispatch → kill). Son dernier message : `FileIDTreeGetVRefNumForDevice(...) returned -36`.
- **0419** : sous macOS, le framebuffer accepte les sélecteurs inconnus (15, 22, 29, 33, 57, 83), avec des sorties à zéro. Flashé, mais toujours aucun swap ni image : l'écran garde le texte.
- **0420 (compilé, pas flashé)** : `iokit/Kernel/arm/B2LMedia.cpp` (SweetMedia de guacamole 0017). C'est un IOMedia pour la tranche racine `b2lufs0pN`, pour que Disk Arbitration et lsd trouvent le volume racine.
- **À faire ensuite** : flasher et tester 0420 (lsd). Pour l'affichage, trouver pourquoi WindowServer ne fait jamais swap_begin/swap_end. Pistes : notification d'écran branché jamais envoyée, ou patch QuartzCore `framebuffer_pixel_format` de guacamole (tools/patch-macos27-framebuffer-format.py).
