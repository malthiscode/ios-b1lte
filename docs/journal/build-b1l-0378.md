# B1L-0378 — USB étape 4 : outil complet (écran, toucher, fichiers, apps, sideload) (set v168)

## But
Demande du propriétaire : « un outil complet pour faire tout ce qui pourrait être nécessaire pour le port iOS via USB, et de quoi sideloader une app ». Tout passe par le port série du téléphone (0376/0377), sans TWRP.

## Changement
- **Noyau**
  - `b2l_usb_tools.c` (nouveau, `bsd/conf/files`).
    - Écran : `redwood_fb_scanned` lit l'image réellement affichée, c'est-à-dire l'adresse IDMA du DECON (`b2l_fb_scanout`, `B2LFramebuffer.cpp`) et la longueur de ligne IDMA_SRC_SIZE. La première capture montrait la console de démarrage, car iOS affiche des surfaces sans copie.
    - Toucher : `touch X Y [X2 Y2 [MS]]` en millièmes de l'écran (tap 60 ms, glissé 300 ms par défaut, pas de 8 ms).
    - Boutons : `button lock|home|up|down [MS]`.
    - Fichiers en root : `ls`, `stat`, `mkdir`, `rm`, `rmdir`, `mv` (chemins absolus seulement).
    - Apps : `sb …` dépose une requête pour l'agent de SpringBoard (sysctl `kern.redwood.usb_sb`).
    - `lsreset` : renomme les magasins LaunchServices en `.b2l-usb-N` (rien n'est supprimé), puis tue lsd et SpringBoard.
    - `reboot`.
  - `redwood_dwc3.c` :
    - `get PATH` envoie un fichier (`FILE taille`, octets, `END`, puis CRC32) ;
    - `put PATH SIZE [MODE]` reçoit un fichier. Il est écrit à côté (`PATH.b2l-put`, fsync), puis renommé par-dessus PATH seulement si toute la taille est arrivée ; le CRC est donné. Délai de 10 s sans données → abandon, et la cible est intacte.
  - `vfs_syscalls.c` : aides noyau rename, unlink, rmdir, mkdir (`patches/0113-b2l-usb-vfs-helpers.patch`).
- **SpringBoard** : `b2l-springboard-v8.dylib`. L'agent lit la sysctl toutes les 0,3 s et répond sur stderr (lignes `U SpringBoard| sb: N …`). Commandes :
  - `launch ID` ;
  - `open URL` ;
  - `apps` (via `LSApplicationWorkspace`) ;
  - `register` et `unregister` d'un `.app`.
- **Mac** : `b1l-tools/b2l-usb.py` (une commande par fonction, `help` pour la liste). L'app de test `b1l-tools/test-app` (`build.sh` → `B2LHello.ipa`, `dev.b2l.hello`) sert à vérifier le sideload.

Sauvegardes : `.before-0378` pour chaque fichier modifié.

## Résultat
BOOT-OK (boot `49963296…`), SYSTEM-OK. Testé par USB après rebranchement du câble.
- **Marche :**
  - console `uptime`, `ps` ;
  - fichiers : `ls`, `stat`, `mkdir`, `mv`, `rm`, `rmdir`. Un `push` puis `pull` de 300 Ko rend un fichier identique (CRC vérifié) ;
  - toucher (tap, appui long, glissé) et boutons home, volume + et − ;
  - `apps` (251 apps) ;
  - `launch com.apple.Preferences` : Réglages s'ouvre (vu par le propriétaire) ;
  - `open https://example.com` ouvre Safari, `open App-prefs:root=General` répond ok ;
  - sideload de B2LHello : copié, reconnu par LaunchServices (« B2L Hello »), lancé (pid 851).
- **Défauts :**
  - **Capture d'écran :** l'en-tête arrive (720x1520, 5888 octets par ligne, l'adresse IDMA). Mais l'outil Mac, en lisant mal l'en-tête, a quitté en plein envoi. Le port s'est fermé, l'image est restée à moitié envoyée, et le lien USB s'est figé jusqu'au rebranchement (le téléphone, lui, marchait).
  - **Réponses de l'agent :** `launch` répond « failed » même quand l'app s'ouvre. `register` et `unregister` échouent vraiment : lsd les refuse venant de SpringBoard.
  - **`lsreset` :** l'outil s'est rabattu dessus, ce qui tue SpringBoard. Le propriétaire a vu la roue sur fond noir, et l'a pris pour un plantage de backboardd, dont le pid 63 n'a pourtant pas changé.
  - **Noms des magasins mis de côté :** ils sont numérotés à partir de 1 à chaque appel, donc un second `lsreset` heurte les noms du premier.
  - **Console :** une ligne de plus de 128 caractères est coupée, puis exécutée coupée.
  → 0379.
