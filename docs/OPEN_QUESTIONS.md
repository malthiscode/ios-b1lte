# Questions ouvertes

- **Licence du port** : tranchée (D5, `NOTICE.md`). Restent : la licence de `gpu/mesa/hakios-drm/` (aucun en-tête) et
  celle des images BMP (logo HakiOS) de `boot/firmware/`.
- **Numéro de série du téléphone** dans l'historique de `b1l` (`docs/build-0053.md`, 0064, 0065, 0068, 0069…) : à retirer de
  la doc de la branche refactor. L'historique local le garde ; ne jamais pousser ces commits.
- **Reconstruction du noyau** : quel est l'ordre d'application voulu des patches 0100..0113 et des fichiers d'Apple copiés en
  entier dans `xnu-overlay/` ? Aujourd'hui, seul le `xnu/` modifié à la main fait foi.
- **Warnings du compilateur** : le build de production passe `CWARNFLAGS=-w CXXWARNFLAGS=-w`. Le nombre réel de warnings
  n'est donc pas connu (voir `perf/BASELINE.md`).

## Phase 1 (détail dans `analysis/*`, section « Questions ouvertes » de chaque étude)

- **DTB du S10+** : S-Boot ou Mu lisent-ils la DTB ajoutée au paquet ? Si oui, le S10 démarre avec celle du S10+ depuis le début.
- **Version du loader flashé** : le FD date du 2026-11-28 et rien ne le relie à une version de `XnuLoader.c`.
- **État réel d'iOS en 0388..0472** : des hunks macOS touchent du code commun, et il n'y a aucune note de build.
- **Fréquence GPU réelle** : 650 ou environ 676 MHz ? Lire la ligne `B2L GPU DVFS: request` d'un journal récent.
- **Isolation GPU** : son absence est-elle un choix assumé de port de démonstration ? Le G76 a 8 AS.
- **Sélecteurs 0x7c et 0x7f, IRQ job, JS2** : sont-ils utilisés en pratique ?
- **ACPM canal 5** : il est partagé entre le fil thermique et le DVFS GPU, sans verrou commun trouvé.
- **Exynos 9820** : PAC absent ? GIC v2 ou v3 ? Fréquence de `CNTFRQ` (26 MHz d'après `B2L.h`) ? PSCI sous S-Boot/Mu ?
- **Licences** : `B2LWifi.cpp` reprend la structure de `bcmdhd` (GPL) ; scion est MIT à `a6f4bc38` et APSL à HEAD chez eux ;
  la branche `mtk` (Mali) n'a pas de licence visible ; `product-id` D94 tiré d'un DT Apple.
- **Anciens jeux GPU** publiés à chaque démarrage (`b2l-gl-v9`, `b2l-metal-v5`, `B2LMetalV3`) : encore utiles ?
- **Repli CPU après 3 démarrages** (`B2LMetalAccel.cpp:70-79`) : il n'est jamais annulé. Est-ce voulu ?

## Phase 2

- **Payload userspace** : `scripts/build-userspace-bootstrap.py` ne sait plus le régénérer (« Derived cache does not fit
  original handoff length »). Il est exclu de Git (dérivé d'Apple) ; il faut une copie locale pour construire le noyau.
- **B1L-0466 sur iOS** : le correctif « matches » des contraintes de lancement non évaluables (pensé pour macOS) s'applique
  aussi à iOS. Est-ce voulu ?
- **qemu absent** de la machine de build : `test-secondary-entry` et `test-cpu-entry-guard` sont sautés (code 77).
- **Audit de phase 1** : il disait `B2L_COUNTER_HZ` inutilisé, à tort (`B2LCPU.cpp:301`). Les autres « code mort » de
  l'audit sont donc revérifiés un par un avant suppression.
- **Sous-modules de Mu_Basecore** : réglé (`SUBMODULES=` dans `boot/firmware/mu-basecore/UPSTREAM`).
- **`test-exec-graphics-diag`** ne couvre que le diagnostic CG.

## Phase 3

- **Diagnostic batterie + GPU de B1L-0439** (`drivers/battery/B2LBattery.h:407`, « remove when done ») : il sert encore au
  travail macOS (coupures PMIC). Le retirer quand le propriétaire dit que l'enquête est close.
- **Sonde USB « étape 1 »** (`drivers/usb/B2LUsb.h`, B1L-0374, lecture seule) : encore utile ?
- **Magic `B2LXNU01`** : gardé. Ce n'est pas du code mort mais un refus explicite des vieilles images BOOT.
- **Littéral PERI0 de `DeviceTree.c`** : `b2l_soc.h` n'est pas encore visible du loader (il vit avec le noyau).
- **Démons relancés en boucle (B1L-0473, iOS)** : wifip2pd et fairplayd.H2 quittent tout de suite et launchd les
  relance toutes les 10 s (12 lancements/min, plus autant de xpcproxy). wifip2pd écrit seulement « Sandbox check
  failed: No such process » ; fairplayd.H2 n'écrit rien. Les désactiver (override launchd, écriture sur le téléphone) ?
  Le coût CPU d'un lancement n'est pas mesuré. Au démarrage, analyticsd plante 3 fois, ainsi que
  MessagesBlastDoorService et biomed.

## Set Metal v170 (iOS, 2026-12-05)

- Le set iOS v170 est construit depuis le pilote actuel (`gpu/metal/scion`) avec la Mesa du set v169. Le pilote embarque
  les changements faits pour macOS depuis v169 (B1L-0422 à 0471) qui ne sont pas sous `#if TARGET_OS_OSX`. Ce sont :
  - un gestionnaire SIGBUS/SIGSEGV pour tout le processus (0470) ;
  - les tas pleins qui rendent la ressource au lieu de nil (0466) ;
  - le protocole MTLCommandBuffer ajouté (0465) ;
  - le format 94 servi en BGRA8 (0459) ;
  - des fichiers `.bc` écrits dans /private/tmp (0449, 0452) ;
  - des journaux.
  L'état exact du pilote v169 n'a jamais été committé, donc on ne peut pas reconstruire v169 + le seul correctif du
  sampler. À surveiller sur le téléphone.
- Le noyau macOS dans BOOT n'est pas reconstruit : il attend toujours le set v169 de macOS. Au prochain build du noyau
  macOS, il faudra construire le set macOS v170 (`scripts/build-metal-macos.sh`, défaut maintenant v170).

## B1L-0484 — combien de tampons d'écran backboardd alloue-t-il ?

backboardd n'alloue qu'une surface de la taille de l'écran et affiche en alternance celle-ci et la surface du
noyau : double tampon. Qu'est-ce qui fait passer CoreAnimation/IOMobileFramebuffer à trois tampons sur un vrai
iPhone (propriété du framebuffer, réponse d'un sélecteur, autre) ? Non vérifié, à chercher avant tout nouveau
travail sur le triple tampon.

## B1L-0487 — triple tampon de CoreAnimation (réponse partielle à la question B1L-0484)

Trouvé dans QuartzCore 23G90 (désassemblage du cache partagé, `static-work/orig`) :

- `-[CAWindowServerDisplay tripleBuffered]` rend `presentation_latency() != 0` (`CA::WindowServer::IOMFBDisplay`, champ
  à +29488). Ce champ est écrit par `IOMFBDisplay::finish_update` et `IOMFBDisplay::can_update_`, sous des conditions
  qui lisent des drapeaux de l'écran (+656 bit 63, +672 & 0x1c00) et deux `ca_debug_options` (+0xc1, +0xe2).
- Réglages présents dans le binaire : `CA_FORCE_TRIPLE_BUFFERED_LATENCY`, `CA_LOG_TRIPLE_BUFFERING`,
  `CA_ENABLE_PREFERS_TRIPLE_BUFFERED_LATENCY`, `CA_FORCE_DOUBLE_BUFFERING`.
- QuartzCore attend aussi des rappels « buffer libéré » d'IOMobileFramebuffer (`iomfb_relbuf_info`,
  `IOMFBDisplay::wait_for_relbuf_info`) ; notre noyau n'envoie que la notification vsync (type 5).

Pas vérifié : la valeur attendue par `CA_FORCE_TRIPLE_BUFFERED_LATENCY` (0487 essaie `1`), le lien exact entre les
`ca_debug_options` +0xc1/+0xe2 et ces noms, et le format des rappels relbuf.

## B1L-0488 — pourquoi CA reste en double tampon (suite de B1L-0487)

Trouvé dans QuartzCore 23G90 (`static-work/orig`) :

- Table des `ca_debug_options` à `0x1e6202de8` (353 noms) ; octets à `0x1ecd9d46c + index`.
  - `CA_FORCE_TRIPLE_BUFFERED_LATENCY` est l'index 0xc1, confirmé.
  - 0xe2 est `CA_DISABLE_ARBITRARY_PRESENTATION_LATENCY`.
  - `CA_FORCE_DOUBLE_BUFFERING` (0x7d) ne sert qu'à `CAMetalLayer` et `CAEAGLLayer`, pas à l'écran.
  - `CA_ENABLE_PREFERS_TRIPLE_BUFFERED_LATENCY` n'est lu nulle part par une lecture d'octet directe.
- La latence de présentation (+29488) est écrite à trois endroits :
  - `set_presentation_latency` (case 0x960 de la table, appelée seulement par `IOMFBServer::frame_info_callback`), qui prend le minimum avec `refresh_rate()` ;
  - `finish_update` ;
  - `can_update_`, avec un chemin « forcé » (option 0xc1) qui n'est pris que si la case 0x928 de la table rend faux et si les octets +3901/+3902 du rendu le permettent.
  - Le chemin naturel demande aussi les drapeaux d'écran +672 & 0x1c00 et +656 bit 63.
- `IOMFBDisplay::swap_wait` est appelé depuis `can_update_` au début de chaque image. `swap_wait_timeout` le rappelle toutes les 100 µs tant qu'il rend « pas fini ». 0488 s'en sert : l'attente de l'écran passe de SwapEnd à SwapWait.

Pas vérifié :

- d'où viennent les drapeaux +656/+672 (propriétés IOMFB ? sélecteurs refusés 22/27/29/33 ?) ;
- si nos rappels « frame info » (sélecteur 74) devraient appeler `frame_info_callback` ;
- ce que rend la case 0x928.

## iOS 27 (branche `ios-27`, `docs/ios27.md`)

- **Données inconnues dans USERDATA** vers 259–287 Gio (sondage d'un bloc par Gio, 2026-12-09) : ni HFS ni journal
  B2L. Origine pas cherchée (restes d'Android ou d'une ancienne image ?). La tranche iOS 27 (128..160 Gio) les évite ;
  un sondage par Gio ne prouve pas que 128..160 est vide partout, mais `flash-delta.sh` compare chaque bloc de 4 Mio.
- **Réglages appliqués à la racine iOS 26 après B1L-0250** (`set-root-prefs.sh`, `set-launchd-env.sh`) : aucune
  trace écrite de ceux qui ont été passés. La racine iOS 27 part de `build-ios-root.sh` + `prepare-ios-root.py` ; ce qui
  manquera se verra au démarrage.
- **Bibliothèque SpringBoard `b2l-springboard-v9.dylib`** semée par le noyau : écrite pour SpringBoard 23G90. Pas
  vérifié qu'elle ne casse pas SpringBoard 24B119 (coupure possible : `b2l_sb_inject=0`).
- **`b2l_apps_layout.h`** nomme le conteneur LaunchServices d'iOS 26 par son UUID
  (`5FD6E102-…`) : sur iOS 27 ce dossier n'existera pas (le renommage échoue sans effet ?). Pas vérifié.
- **Magasin `b2l-cache-2.bin`** : 0,51 Gio libres sur SYSTEM ; l'allocation HFS peut dépasser 8 extents, que le
  chargeur refuse (alors : pas de cache, émulation seule, sans dégât). À vérifier après création.
- **Région partagée** : HakiOS a dû passer à 7 Gio pour le cache 24B119 `iPhone12,1`. Le nôtre (`iPhone17,2`) est à
  mesurer avant de toucher au noyau iOS (6 Gio aujourd'hui).

## SPI2 du codec CS47L93 sur le S10 (2026-12-09)

Le DTS de la carte ne donne que la broche CS de SPI2 (`gpp0-7`, fonction 2) ; l'horloge, MOSI et MISO sont dans le
`.dtsi` du 9820, que nous n'avons pas. Par analogie avec CS sur `gpp0-7`, ce seraient `gpp0-4..6`, mais rien ne le
prouve. À lire sur le téléphone (configuration des broches laissée par S-Boot) ou dans les sources Samsung.

Réponse partielle (B1L-0496) : `exynos9820.dts` de Samsung (`spi2-bus`) donne bien `gpp0-4`, `gpp0-5`, `gpp0-6` en
fonction 2. Quelle broche est l'horloge, la sortie ou l'entrée reste déduit de l'ordre des broches USI (horloge, sortie,
entrée, CS) ; B1L-0496 le vérifie en lisant l'identifiant du codec.
