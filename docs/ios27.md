# iOS 27 sur le Galaxy S10, à côté d'iOS 26 et de macOS 27

Branche `ios-27`. État : **en cours, jamais démarré.** Ce document dit ce qui est mesuré, ce qui est décidé et ce qui
reste à faire. Les doutes sont dans `docs/OPEN_QUESTIONS.md` (section iOS 27).

## 1. Étude : comment HakiOS fait démarrer iOS 27

Source : https://github.com/oosexgang/hakios-xnu-kernel, branche `common` (lue le 2026-12-09, `e72c3ed`) :
`darwin/README.md`, `darwin/tools/unpack.sh`, `darwin/tools/mkimage26.py`, `Documentation/darwin26-boot.md`,
`kernel/patches/README.md`.

| Sujet | HakiOS | Nous (iOS 26) |
|---|---|---|
| IPSW | 27.2 (24B119), fichiers `iPhone12,1` | 26.6.2 (23G90) `iPhone17,2` ; iOS 27 : **27.2 (24B119) `iPhone17,2`** (d94ap) |
| Noyau | xnu-12377 compilé (pas de KDK Apple dans l'image), le même pour Darwin 26 et 27 | xnu-12377 + KDK 26.5 pour compiler ; **le même noyau iOS sert iOS 26 et iOS 27** |
| Racine | image APFS **en lecture seule** (fichiers choisis par `select-system.py`), en RAM (`md0`) ou dans leur partition `darwin` ; `/private/var` en RAM, ou volume APFS de données sur la flash (`var_store`) | **HFS+ journalisé, en écriture**, copie complète de l'OS et des cryptex, dans une tranche de USERDATA |
| Cache dyld | `pacstrip cache` (tout le cache, corecrypto compris) puis `fips26.py` (HMAC FIPS de corecrypto recalculée ; valeurs de 27.2 connues) | `nc-static apply` (corecrypto **exclu**, émulé par le noyau) : pas de correction FIPS nécessaire |
| launchd | leur `stage0` à la place de `/sbin/launchd` (monte une petite image `/hakios`, lance leur `init`, puis `launchd.darwin`) ; tâches remplacées par les leurs, cache `xpc/launchd.plist` réécrit, `launchd_unsecure_cache` | launchd d'Apple, cache de tâches d'Apple, `launchd_unsecure_cache=1` ; réglages par `scripts/prepare-ios-root.py` et par le noyau au démarrage (`b2l_userspace_seed.h`) |
| Daemons | bibliothèques insérées par le noyau (`kern.exec_inject`) : rétroéclairage, fond d'écran, barre d'état… | bibliothèque SpringBoard publiée par le noyau (`b2l-springboard-v9.dylib`), apps, Wi-Fi, BT, audio, Metal semés depuis SYSTEM |

Ce que Darwin 27 demande au noyau xnu-12377 (`Documentation/darwin26-boot.md`, « Darwin 27 ») et où on en est :

| Besoin | HakiOS | Chez nous |
|---|---|---|
| région partagée > 6 Gio (le cache + 512 Mio de glissement) | 7 Gio | macOS : 8 Gio ; iOS : 6 Gio → **à mesurer sur le cache 24B119 `iPhone17,2`** |
| `security.mac.lockdown_mode_state_public` | ajouté | déjà là (B1L-0408, `lockdown_mode.c`) |
| `posix_spawnattr` de 0x100 octets | relu au bon décalage | déjà là (B1L-0427, `kern_exec.c`) |
| `ATTR_CMN_FULLPATH` valide sur le volume | ajouté (APFS) | rien à faire : HFS déclare `ATTR_CMN_VALIDMASK` (tous les bits) |

Choix : **on garde notre méthode d'iOS 26** (racine HFS en écriture, launchd d'Apple, semis par le noyau), parce que
toutes les fonctions qui marchent sous iOS 26 en dépendent ; on reprend de HakiOS ce qui est propre à iOS 27 (les
besoins noyau ci-dessus, et leurs constats d'espace utilisateur si on les rencontre : libEDR, ScreenTimeAgent, chiens
de garde).

## 2. Sauvegardes (hors git)

`~/Developer/s10-port/backups/ios27-pre-2026-12-09/` :
- `boot-0490.img` : copie de `out/b1l-metal-0490/boot.img`, SHA-256 `bd96028f…87ce33` (vérifié) ;
- `boot-phone-read.img` : BOOT lu sur le téléphone (TWRP, lecture seule), 57 671 680 octets, SHA-256 `368e9bc5…3220ff` ;
  ses 50 085 872 premiers octets sont exactement l'image 0490, le reste n'est pas nul (restes d'images plus anciennes) ;
- en-têtes lus : `hdr-*.bin`, `system-hdr.bin`, `probe.bin`. USERDATA n'est pas sauvegardé.

## 3. Place dans USERDATA (mesuré le 2026-12-09, TWRP, lecture seule)

USERDATA = `sda34`, 487 930 860 Kio (465,3 Gio), secteurs de 4096 octets. En-têtes HFS (octet 1024) :

| Décalage | Contenu |
|---|---|
| 0 Gio | HFSX, 8 388 608 blocs de 4096 = 32 Gio (iOS 26) |
| 32 Gio | zéro |
| 64 Gio | HFSX, 16 777 216 blocs = 64 Gio (macOS 27) |
| 128 Gio | zéro |

Sondage d'un bloc de 4 Kio par Gio : 32..63 et 128..258 Gio tout à zéro ; **données inconnues** à 259, 261–263,
267–271, 274 et 287 Gio (ni HFS ni journal B2L : le journal persistant est dans les 16 derniers Mio de SYSTEM).

**Tranche iOS 27 : 128..160 Gio** (32 Gio, demande du propriétaire), `rd=b2l-userdata b2l_root_off_gib=128 b2l_root_gib=32`.
Elle suit macOS, n'écrase rien de mesuré et reste loin des données inconnues.

## 4. Menu et BOOT

- Menu XnuLoader : **Boot iOS / Boot iOS 27 / Boot macOS / Stay here / Reboot to recovery / Reboot**. iOS 27 seulement
  sur choix explicite ; le compte à rebours démarre toujours iOS 26.
- Pas de troisième noyau : iOS 27 prend le **noyau iOS** (premier bloc `B2LXNU02`), avec ses propres boot-args
  (`XnuLoader.c`). BOOT 0490 fait 50 085 872 octets sur 57 671 680 ; un troisième noyau (~23 Mo) n'y tiendrait pas.

## 5. Cache natif d'iOS 27

`b2l_native_cache=2` : second magasin `b2l-cache-2.bin` sur SYSTEM, lié à la racine iOS 27 ; iOS 26 garde
`b2l-cache.bin` (`=1`) sans changement. Le chargeur prend l'identité de la racine dans la tranche (USERDATA + 128 Gio).
Sans le cache natif, les fichiers de SYSTEM (Wi-Fi, BT, audio, Metal) ne seraient pas lus : `b2l_system_hfs_ok` n'est
posé que par `b2l_start_native_cache`.

Place : SYSTEM a **0,51 Gio libres** (134 347 blocs, en-tête lu le 2026-12-09) ; le magasin iOS 26 fait 5,52 Gio et en
utilisait 69 575 cellules de 24 Kio (journal B1L-140). Magasin iOS 27 prévu : 469 753 856 octets (19 114 cellules),
créé par `ADD_CMD="bash tools/host/add-native-cache2.sh HEADER 469753856" tools/host/system-add-fast.sh native-cache2`.

## 6. Racine iOS 27

`sudo env IPSW_DIR=… REPO=… NAME=ios27-userdata CACHE_SRC=… CACHE_ORIG=… bash tools/host/build-ios-root.sh` (même
chaîne qu'iOS 26 : copie OS + cryptex, `prepare-ios-root.py`, cache traduit par `nc-static apply`, `macho-apply`).
Écriture dans USERDATA à 128 Gio : `flash-delta.sh` avec un décalage (seuls les blocs différents passent par l'USB).

## Résultats sur le S10 (2026-12-09)

- **0491** : menu avec l'entrée iOS 27 ; iOS 26 démarre toujours jusqu'à SpringBoard (~140 s).
- **Racine** écrite dans USERDATA 128..160 Gio (8192 blocs relus), `b2l-cache-2.bin` (469 753 856 octets) ajouté à SYSTEM.
- **Premier démarrage d'iOS 27** : tous les services montent, mais l'écran reste vide. Chaque `SwapEnd` est refusé
  (`e00002c2`) : iOS 27 envoie un enregistrement plus long que 0x588 octets, comme macOS 27. Corrigé en 0492.
- **0492** : l'écran s'affiche (constaté par le propriétaire). Le Liquid Glass est rendu sans les artefacts, déchirures
  ni blocs d'iOS 26, et paraît un peu plus fluide (impression, pas de mesure). Wi-Fi et Bluetooth sont listés, et
  l'accélération GPU est active. Dans le Control Center et la Calculatrice, les symboles n'apparaissent qu'en contours
  gris, sans leur blanc : c'est le dessin GPU de SpringBoard décrit dans `docs/gpu/ARCHITECTURE.md`, qui reste à corriger.
- **Réglages** tués trois fois par le chien de garde de FrontBoard (`0x8badf00d`), dont une fois sur la page Wi-Fi.
  Rapports `.ips` dans `/var/mobile/Library/Logs/CrashReporter` ; la cause n'est pas encore analysée.
- **Clavier lent** : le correctif de dictée B1L-0164 visait le sous-cache .03 d'iOS 26. Sur 24B119, les mêmes méthodes
  sont dans .01 (UUID `72d1e6cb…`). Le correctif reconnaît maintenant les deux caches ; clavier fluide en 0493 (propriétaire).
- **0493** : le menu ne démarre plus qu'iOS 27 (et macOS). `b2l-cache.bin` d'iOS 26 a été supprimé de SYSTEM : il faisait
  5 788 123 136 octets, qui sont maintenant libres. La tranche 0..32 Gio de USERDATA garde l'ancienne racine iOS 26,
  qui n'est plus démarrée.
- **Journal 0492** (`out/logs/kernel-0492-ios27.log`, hors git) : `watchdogd`, `wifip2pd` et `fairplayd.H2` sont
  relancés chacun ~315 fois (sortie propre au bout de 0,06 à 2 s). Leur coût sur la fluidité n'est pas mesuré.
  Au premier démarrage, `contextstored` a réessayé en boucle de créer `knowledgeC.db`, tant que
  `/var/mobile/Library/CoreDuet` n'existait pas ; le dossier existe maintenant.

## Retours du propriétaire après 0493, et causes trouvées (2026-12-09)

| Symptôme (propriétaire) | Cause, d'après les journaux et le code d'Apple | État |
|---|---|---|
| Bluetooth impossible à activer | `bluetoothd` plante à chaque lancement (`EXC_BAD_ACCESS` à 0x350). `b2l-bluetool` force sa plateforme Broadcom à des adresses de retour du `bluetoothd` d'iOS 26 (UUID `DA7ADF00…`) ; celui d'iOS 27 (`D7EEB6C7…`) ne correspond pas, la plateforme reste NULL. | v4 : sites d'iOS 27 (0x16 à +0x517f80), à tester |
| Wi-Fi : le mot de passe est pris, la connexion ne finit jamais | IO80211 d'iOS 27 (`__dispatchAsyncAssocEvent` 0x28cd26b9c) lit le résultat d'une association à +532 et son drapeau à +536 ; le pilote écrivait ceux d'iOS 26 (+452, +456). | corrigé, à tester |
| (même) | `SCAN_RESULT` et `CURRENT_NETWORK` font 2280 octets sous iOS 27 (Scion, `docs/ios27/WIFI.md`) ; le pilote n'en remplissait que 1164. | corrigé, à tester |
| Réglages lents sur la page Wi-Fi | Réglages tués 3 fois par FrontBoard (`0x8badf00d`). Le rapport `.ips` (1 Mo, root) n'a pas pu être lu par la console USB. | cause inconnue |
| Aucun son sur le haut-parleur, volume réglable | Le pilote reçoit les trames (`lost=0`), allume l'ampli (`amp=on`, pas de sourdine) et en joue des millions ; rien ne s'entend. | diagnostic `peak=` ajouté à `ios-stop` |
| Captures d'écran absentes de Photos | Aucun fichier dans `/var/mobile/Media/DCIM` (pas de `100APPLE`). | à analyser |
| Calendrier (et une autre app) restent noirs | Widgets du Calendrier : « Content load failed » dans WidgetRenderer ; l'app elle-même pas encore analysée. | à analyser |
| Icônes en contours gris, sans plein blanc | Dessin GPU de SpringBoard (`docs/gpu/ARCHITECTURE.md`). | à faire |

Scion-Project/hackios-xnu-kernel (S9, iOS 27) note aussi que `bluetoothd` d'iOS 27 utilise le « scan core » et le
« LP core » d'Apple, absents de la BCM4361, puis redémarre (raison 701). Ils le règlent par des préférences
(`com.apple.MobileBluetooth.debug` : `ScanCore/EnableScanCore` NO, `LowPowerCoreScan/DisableLowPowerCoreScan` YES).
À appliquer ici seulement si la BCM4375 montre le même redémarrage.

### Après 0494 (2026-12-09)

| Retour | Ce que montrent les journaux | État |
|---|---|---|
| Wi-Fi et Bluetooth | Fonctionnent comme sous iOS 26 (propriétaire). | réglé (0494) |
| Son robotique (musique de Safari, sonnerie de test) | Le noyau reçoit toutes les trames sans perte ni resynchronisation (lecture de 12,87 s : 617 984 trames). Le défaut est donc avant le noyau. Le plug-in prend à chaque horodatage du fil temps réel le verrou des appels de propriétés ; HakiOS l'a retiré le 18 novembre. | plug-in v3 (HakiOS `common` f9ef8c6) avec un compteur des cycles sautés par le HAL, à tester |
| Micro | Le S10 n'a pas de `/dev/hakios-mic` : aucun pilote de capture dans le noyau. Le plug-in v3 annonce les 4 canaux qu'iOS 27 attend. | pilote micro à écrire |
| Safari : rendu des pages | CPU : le plug-in Metal refuse le GPU à `com.apple.WebKit.GPU` (pages blanches, B1L-0294), et le JIT est coupé. | constat |
| Safari : téléchargement jamais terminé | `download failed: WebKitBlobResource Code=1`. | à analyser |
| Météo : rien ne charge, plante | `HakiosMali: a buffer of 134217728 bytes cannot be entered into the GPU's address space`, puis `PANFROST_CREATE_BO failed (err=12)`, Metal inutilisable, SIGTRAP au bout de 4,5 s. Tous les programmes partagent un seul espace d'adresses GPU de 4 Go, et chacun y réserve 128 Mo pour son tas de tuiles (16 Mo réellement alloués). | à corriger (côté GPU) |
| Bourse, App Store : chargement infini | Rien de décisif. `EntitlementsProviderErrorDomain 3001` et storefront AMS absent. | à analyser |
| Captures d'écran absentes de Photos | Aucun fichier dans `DCIM`. assetsd : `failed (Operation not supported) to update class` (classe de protection des fichiers, que la racine HFS n'a pas). Le lien avec les captures n'est pas prouvé. | à analyser |
| Calendrier tout noir | Aucune ligne de `MobileCal` pendant l'essai. | à analyser |

### Icônes du Control Center réduites à leur bord (photo du propriétaire, 0494)

Les symboles des modules (rotation, lampe, minuteur, calculatrice, appareil photo, enregistrement, scanner, lecture)
n'ont que leur bord anti-crénelé, sans le plein blanc ; ceux du module de connexion (avion, Wi-Fi, Bluetooth) sont justes.
SpringBoard a le GPU (`b2l_gpu_icons=1`) et dessine ces symboles avec RenderBox : `path_distance_fragment` pour le bord,
`path_interior_fragment` pour l'intérieur, tous deux sur une cible RGBA16Float (format 115) sans mélange fixe. Le bord
sort, l'intérieur non : c'est la passe d'intérieur qui est en cause. Elle n'est pas refusée (aucune ligne `B2L REFUSED`),
donc son module n'est pas envoyé au Mac (`b2l_dump_module` ne part que sur un refus). Étape suivante : envoyer ce
module au Mac et comparer son NIR avec ce que fait le shader d'Apple (lecture du tampon d'image, comptage d'enroulement).

### Après 0495 (2026-12-09)

- Haut-parleur : le son n'est plus haché avec le plug-in v3 (propriétaire). L'audio Bluetooth reste haché.
- Météo : ne plante plus (tas GPU de 32 Mo), mais ne trouve aucun lieu.
- Icônes du Control Center : inchangées. Les copies des shaders `path_*` vers `/private/tmp` échouent toutes
  (« failed » : le bac à sable des apps l'interdit). Il faut les envoyer par la console USB (`b2l_dump_linked`).
- Geometry Dash (OpenGL ES) : le jeu dessine et présente (`b2l-gl-app: present ... by the GPU`, trois IOSurfaces en
  rotation), mais l'écran garde une image figée ; la bonne image n'apparaît que dans l'animation de fermeture. Piste :
  backboardd ne relit pas une IOSurface déjà importée quand une autre app la réécrit.
- Téléchargements Safari : toujours bloqués à la fin.
