# B1L-0379 — USB étape 5 : corrections de l'outil complet (set v168)

## Pourquoi
Défauts relevés en 0378 (voir sa fiche) : la capture d'écran fige le lien, l'agent répond faux, `lsreset` tue SpringBoard, la console coupe les longues lignes.

## Changement
- `redwood_dwc3.c` (sauvegarde `.before-0379`) :
  - `shot_drop()` abandonne l'image ou le fichier en cours d'envoi et ferme le fichier d'un `get`. Il sert quand le Mac ferme le port (et le transfert IN en attente est alors terminé), et lors d'une coupure du lien.
  - Avant de relâcher l'arrêt d'un point de sortie, le transfert en cours est terminé, comme dans le pilote dwc3 de Linux (`__dwc3_gadget_ep_set_halt`).
- `redwood_usb_acm.h` (`.before-0379`) : ligne de console de 1024 caractères au lieu de 128. Une ligne trop longue est ignorée, jamais exécutée coupée.
- `b2l_usb_tools.c` (`.before-0379`) :
  - `lsreset` ne relance que lsd ; `lsreset sb` relance aussi SpringBoard ;
  - les magasins mis de côté portent l'heure dans leur nom (`.b2l-usb-SECONDES-N`), donc un second appel ne heurte plus le premier.
- `b2l-springboard-v9.dylib` (`b2l-springboard.m`, `build-springboard-dylib.py`, `b2l_userspace_seed.h`, `b2l_exec_graphics_diag.h`, `b2l_springboard_payload.h`, sauvegardes `.before-0379`) :
  - `launch` vérifie que l'app est installée, puis répond « requested » ;
  - `register` et `unregister` sont retirés.
- `b1l-tools/b2l-usb.py` (`.before-0379`) :
  - l'en-tête de capture est bien lu ;
  - l'outil attend la fin d'un geste avant le suivant ;
  - le test d'existence est corrigé ;
  - `install` et `uninstall` reconstruisent LaunchServices (lsd seul, `--respring` pour SpringBoard aussi) et attendent que l'app apparaisse ou disparaisse ;
  - une ligne de plus de 1000 octets est refusée côté Mac.

## À vérifier
- Capture d'écran (plusieurs à la suite, et une interrompue exprès) sans figer le lien.
- `install B2LHello.ipa --launch` sans relancer SpringBoard : l'icône apparaît-elle sans `--respring` ?
- `uninstall`, `lsreset` deux fois de suite.

## Résultat
(à remplir)
