# macOS sur le S10 : ce qui est désactivé ou modifié, et pourquoi

Liste tenue à jour à chaque changement de la racine macOS (USERDATA, tranche à 64 Gio).
Chaque ligne dit quoi, pourquoi, où se trouve la sauvegarde et comment revenir en arrière.

## Démons launchd désactivés

Fichier sur le téléphone : `/private/var/db/com.apple.xpc.launchd/disabled.plist` (clé = label launchd, valeur `true`).
Sauvegardes : `~/Developer/s10-port/backups/macos-launchd-0463/` (`disabled.plist.before-0463` = avant, `disabled.plist.0463` = après) ; copie sur le téléphone : `disabled.plist.before-0463`.
Pour réactiver : retirer la clé du fichier et redémarrer.

| Label | Depuis | Pourquoi |
|---|---|---|
| com.apple.bluetoothd | image (Guacamole) | Le Bluetooth macOS n'est pas monté ici ; le démon ne répond jamais et bloque Language Chooser. |
| com.apple.clocksyncd | image (Guacamole) | Attend un service IOTimeSync qui n'existe pas ; bloque WindowServer. |
| com.apple.AppSSODaemon | image | Déjà désactivé dans l'image d'origine. |
| com.apple.filesystems.fskitd | image | Déjà désactivé dans l'image d'origine. |
| com.apple.CSCSupportd | avant 0463 | Déjà présent sur le téléphone. |
| com.apple.mdmclient.daemon.runatboot | avant 0463 | Déjà présent sur le téléphone (gestion MDM, inutile ici). |
| com.apple.security.cryptexd | 0463 | Plante et redémarre en boucle (15 fois en 4 min au démarrage 0462) : pas de SEP ni de Preboot pour monter les cryptex. Coûte du CPU et inonde le journal. |
| com.apple.mobileactivationd | 0463 | Plante en boucle (15 fois en 4 min) : activation Apple impossible sans SEP/identité matérielle. |
| com.apple.AirPlayXPCHelper | 0463 | Plante en boucle (15 fois en 4 min) ; AirPlay ne sert à rien ici. |
| com.apple.audiomxd | 0463 | Boucle sur `BTAudioRoutingRequest UpdateAudioState failed` : environ 1 600 lignes par seconde (380 000 en 4 min), donc du CPU brûlé en continu. Le son macOS ne marche pas encore ; à réactiver quand l'audio macOS sera fait. |

## Fichiers système modifiés

| Fichier | Version | Pourquoi | Sauvegarde |
|---|---|---|---|
| `/System/Library/OpenDirectory/Modules/PlistFile.bundle/Contents/MacOS/PlistFile` | 0461 | Patch Guacamole (`securetoken_helpers_list_unlockrecords` : contexte SecureToken NULL → retour immédiat), adapté à nos instructions PAC remplacées par NOP (`b1l-tools/macos/patch-macos27-plistfile.py`). Sans lui opendirectoryd plantait à chaque vérification de mot de passe. | Téléphone : `PlistFile.before-0461` ; Mac : `backups/macos-account-0458/plistfile/PlistFile.before-0461` |
| idem | 0462 | Tout compte est « non éligible au SEP » (`b1l-tools/macos/patch-macos27-plistfile-nosep.py`) : sinon la première connexion d'un admin crée un SecureToken avec un contexte NULL → opendirectoryd SIGSEGV → erreur 10002 → autologin refusé. Le chemin coupé ajoutait aussi un attribut SEP et pouvait retirer le hash du mot de passe. Avec 0462 l'autologin passe. | Téléphone : `PlistFile.0461` ; Mac : `backups/macos-account-0458/plistfile/PlistFile.0461-on-phone` |

## Réglages système ajoutés

| Fichier | Version | Pourquoi | Pour revenir |
|---|---|---|---|
| `/Library/Preferences/com.apple.universalaccess.plist` (`reduceTransparency` = true, tous les utilisateurs) | 0465 | « Réduire la transparence » : coupe les flous du bureau que SkyLight fait avec MPS (`desktop_window_effects_update`), là où WindowServer plantait après la connexion ; allège aussi le GPU. Effet sur le plantage pas encore vérifié. | supprimer le fichier (il n'existait pas avant) ; copie : `backups/macos-prefs-0465/` |

## Pilote Metal macOS (`/redwood/lib`)

| Version | Changement | Sauvegarde sur le téléphone |
|---|---|---|
| 0463 (libhakiosair) | Bits d'usage de texture privés (0x10000) ignorés au lieu de refuser la texture. | `libhakiosair.dylib.before-0463` |
| 0464 (libhakiosmetal) | `supportsFamily:` répond oui à Apple5 (1005) pour MPSCore seulement : sur macOS, MPS ne descend pas sous Apple5 et n'avait aucun appareil. | `libhakiosmetal.dylib.before-0464` |
| 0465 (libhakiosmetal) | Le command buffer déclare `MTLCommandBuffer` (sinon `MPSCommandBufferImageCache` renvoie nil → WindowServer plantait dans `MPSAutoCache`). Piste tirée des notes de Guacamole. | `libhakiosmetal.dylib.0464` |
| 0466 (libhakiosmetal) | Comparaison méthode par méthode avec le pilote de Guacamole (`NativeBridgeMetalFrontend.mm`). Ajouts : `protectionOptions` sur le tas (WindowServer abandonnait dessus en 0465) ; un tas plein donne quand même la texture au lieu de nil (MPS compte sur `makeAliasable`, que nous ne faisons pas : blur noir) ; `-heap` d'une ressource rend son tas ; SPI `textureWithDescriptor:offset:` / `bufferWithLength:options:offset:` ; `globalTraceObjectID`, `setOwnerWithIdentity:` (refusé, 46), `encodeCacheHintTag/Finalize:` (sans effet) ; journal « does not answer » aussi pour le tas, l'événement partagé, l'état profondeur et l'encodeur d'arguments. | `libhakiosmetal.dylib.0465` |
| 0466 ter (libhakiosmetal) | Filtre de sampler 2 (bicubique) dessiné en linéaire : le Dock et iconservicesagent s'arrêtaient sur « unable to allocate sampler state ». | `libhakiosmetal.dylib.0466b` |
| 0466 bis (libhakiosmetal) | Cache de shaders Mesa par utilisateur dans `/private/var/tmp/b2l-mesa-cache-UID` : `/b2l-dump` est en 0700 root sur macOS, donc WindowServer ne gardait rien et recompilait 25 s de shaders à chaque démarrage. | `libhakiosmetal.dylib.0466a` |
| 0470 (libhakiosmetal) | Une texture posée sur un buffer (ou une IOSurface) n'est plus recopiée au-delà de la fin de sa mémoire. WindowServer plantait en SIGBUS en dessinant une ombre de fenêtre (`hakiosRefreshLiveCopy`) et renvoyait à la fenêtre de connexion. | `libhakiosmetal.dylib.0466c` |
| 0470 b (libhakiosmetal) | Une faute mémoire pendant la recopie d'une texture posée sur un buffer est rattrapée (SIGBUS/SIGSEGV, `sigsetjmp`) : la recopie est abandonnée, la texture n'est plus rafraîchie et le cas est noté « B1L-0470 » dans le journal. WindowServer plantait deux fois sur une écriture dans une page du mappage Mesa qui n'existait plus (ESR 0x92000047) en déplaçant des fenêtres. Cause pas encore trouvée. | `libhakiosmetal.dylib.0470a` |
| 0471 (libhakiosmetal, `hakiosdrawable.m`) | Une texture peut être plus petite que son IOSurface : même pas de ligne, mémoire prise depuis le début. `iconservicesagent` dessine les icônes en 34x78 dans des surfaces de 64x128, et le refus laissait vides les icônes du Dock et des barres latérales. | `libhakiosmetal.dylib.0470b` |

## Noyau macOS (0466)

| Fichier | Changement | Sauvegarde |
|---|---|---|
| `xnu-overlay/bsd/kern/b2l_amfi_constraint.h` | Une contrainte de lancement (LWCR) que notre AMFI ne sait pas évaluer est répondue « correspond » au lieu de « non supporté ». Le XPC Swift de macOS (`PeerRequirement.swift`) s'arrête net sur toute autre réponse : Dock, duetexpertd, appleaccountd et visualintelligenced plantaient en boucle (42 fois en 5 min). Même choix que Guacamole (`sweet_amfi.c`, op 102). Effet : les contrôles d'identité entre processus XPC sont acceptés. | `.before-0466` |
| `xnu-overlay/bsd/dev/b2l_usb_tools.c` | Un fichier poussé par la console USB garde le propriétaire du fichier qu'il remplace, ou prend celui de son dossier. Sans `chown`, un fichier mis dans `/Users/s10` appartenait à root et le compte ne pouvait plus l'écrire. | `.before-0466` |
| `xnu/iokit/Kernel/arm/hid/B2LHID.cpp`, `IOHIDEvent.cpp`, `KernelConfigTables.cpp` (0467) | Le tactile devient un trackpad sur macOS (service `B2LHIDPointer`, logique du SweetHIDPointer de Guacamole, licence MIT) : 1 doigt déplace, tape = clic, tape puis glisse = glisser, 2 doigts défilent, tape à 2 doigts = clic droit, 3 doigts = maintenir. Les événements digitizer ne sont plus envoyés sur macOS. Numérotation des boutons corrigée (clic droit). | `.before-0467` |
| `B2LHID.cpp` (0468, 0469) | Mode absolu au choix : `sysctl kern.b2l_touch_trackpad=0` (le doigt place le curseur et clique où il touche) ; 1 = trackpad (défaut). Journal « pointer event N (type 17) to N client(s) ». | `.before-0468` |
| `xnu/iokit/Kernel/arm/hid/b2l_hid_wire.h` (0470) | Les événements pointeur partent au format de macOS 27 : 0x30 octets, x/y/z en double, boutons à +40. C'est le format mesuré sur ce Mac (macOS 26). WindowServer lit la file du noyau sans conversion et jetait l'ancien format de 0x20 octets : il n'y avait ni curseur ni clic. Le défilement garde son ancien format, qui n'a pas changé. | `.before-0470` |
| `B2LFramebuffer.cpp`, `B2LBlit.h` (0471) | Le curseur est visible. WindowServer l'envoie comme calque 1 (surface de 128x128), puis ne renvoie que le calque qui a changé ; le calque 0 partait en zéro-copie et le curseur n'était jamais redessiné. Tant qu'un calque au-dessus du 0 existe, l'image est composée dans la mémoire de l'écran : le calque 0 est recopié s'il a changé (sinon seulement là où était le curseur), puis le curseur est mélangé avec sa transparence (`b2l_blend`). Coût : pas de zéro-copie tant que le curseur est affiché. | `.before-0471` |

## Fichiers du compte s10 préparés (à pousser avec le noyau 0466)

| Fichier | Pourquoi | Copie |
|---|---|---|
| `/Users/s10/Library/Preferences/com.apple.SetupAssistant.plist` | Toutes les étapes de l'assistant marquées comme vues (dont « Forme d'adresse ») pour la version 27.2 / 26B123 : la session va directement au bureau. | `backups/macos-prefs-0466/` (`.before-0466` = original) |
| `/Users/s10/Library/Keychains/login.keychain-db` (**retiré** : renommé `login.keychain.0466-off`, securityd plantait 7 fois après son ajout) | Trousseau « login » absent : macOS affichait « Trousseau introuvable » (deviceUUID) avec un cadenas. Créé sur le Mac avec le mot de passe du compte (vérifié : il s'ouvre). | `backups/macos-keychain-0466/` |

## Compte et réglages (0458)

Compte `s10` (uid 501, admin) créé sans assistant de configuration, autologin, langue française, `SHOWFULLNAME`.
Détails et originaux : `backups/macos-account-0458/` ; mot de passe : `macos-account.txt` (hors git).
