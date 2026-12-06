# B1L-0376 — USB étape 2 : PHY allumé, DWC3 en mode device, port série CDC-ACM (set v168)

## Ce que la sonde 0375 a montré (`out/logs/0375-boot.txt`)
- FSYS0A allumé ; portes d'horloge USB ouvertes (0x200000) ; Q-channels désactivés (0x3f0002 : horloge toujours là).
- DWC3 : GSNPSID 0x33313130 (DWC_usb31 1.10a), GCTL 0x30c12004 (mode device), DCTL 0x00f00000 (RUN_STOP 0), DSTS 0x00d33b04 (DEVCTRLHLT : arrêté), aucun tampon d'événements.
- USBCON (0x10B00000) : CTRL_VER 0x30000, HSP_TEST 0x01000000 (SIDDQ : PHY éteint), PMU USBDRD_PHY_CTRL 0 (isolé).

## Changement
Le pilote de **Jesvi-iOS** est repris (noyau sous APSL 2.0, mention de provenance en tête de chaque fichier) :
- `redwood_dwc3.c`, `redwood_usb_acm.h`, `redwood_usb_glue.h`, `redwood_usb_compat.h` → `xnu-overlay/bsd/dev/` ;
- `sys/redwood_input.h`.

Ce pilote :
- met le DWC3 en mode device, en scrutation (sans interruption) ;
- présente une fonction CDC-ACM, VID/PID de test 1209:0001 ;
- envoie le journal du noyau en direct sur le port série ;
- accepte une petite console de commandes (`help`, `stat`, `uptime`, `sysctl`, `usb`…). Ce n'est pas encore un shell.

Fichiers nouveaux :
- `b2l_exynos9820_usb.c` : la glue du S10, écrite d'après celle du 990 et vérifiée contre les faits Samsung du 9820.
  - Avant toute lecture du bloc USB : vérification de l'alimentation (PMU) et des portes d'horloge (CMU).
  - Séquence de `phy_exynos_usb_v3p1_enable` : isolation PMU coupée, Q-channel, PHY en reset, UTMI, HSP, VBUS forcé (`is_not_vbus_pad`), SIDDQ coupé, reset relâché, PIPE3 au repos.
  - Chaque écriture est relue et notée.
  - Laissés tels que le démarrage les a mis : HSP_TUNE, largeur UTMI, GFLADJ.
- `b2l_usb_stubs.c` : les commandes de Jesvi propres au S20 répondent « not on this phone » ; le tap du journal ; `return` sans effet.
- `b2l_persistent_log.c` (sauvegarde `.before-0376`) : chaque caractère du journal va aussi au tap USB.
- `xnu/bsd/conf/files` (sauvegarde `.before-0376`) : trois fichiers ajoutés.

Le pilote est actif par défaut (`usb_gadget=5`) ; `usb_gadget=0` le coupe. Rien n'est écrit dans le MAX77705.

## Test attendu
Téléphone branché au Mac par USB, démarré sous iOS : `ls /dev/cu.usbmodem*` doit montrer le port ; `screen /dev/cu.usbmodem… 115200` affiche le journal en direct.

## Flash
Noyau seul, set v168. Deux échecs de compilation corrigés (inclusion `vm/vm_kern_xnu.h` ; symbole `redwood_usb_glue_exynos990` absent → renvoie NULL). SYSTEM-OK, BOOT `410bafba…` relu (BOOT-OK). Commande de redémarrage envoyée.

**Résultat.** Côté Mac, 180 s après le redémarrage : aucun port `/dev/cu.usbmodem*`, aucun appareil 1209 dans ioreg. Le téléphone ne s'est pas présenté. Cause à lire dans le journal (`out/logs/0376-boot.txt`, lignes `usb:`).

**Journal (`out/logs/0376-boot.txt`).** Les cinq étapes passent :
- PMU sans isolation ; séquence du PHY relue à chaque écriture ; SIDDQ 0 ;
- reset du cœur en 10 µs ; tampon d'événements en place ; pull-up mis (RUN_STOP) ;
- ligne en **J** (le pull-up du téléphone tire D+).

Ensuite, jusqu'à la fin, seulement « waiting for a host » avec DSTS 0x008e0001 : lien en état 3 (veille), numéro de SOF 0. Aucun reset ni aucun SOF de l'ordinateur ne sont jamais arrivés.

Conclusion : le côté téléphone est prêt, mais D+/D- n'atteignent pas le Mac. Suspect principal : le commutateur USB-C du MAX77705 (ouvert ou dirigé ailleurs après le démarrage). Il n'est pas touché (aucune écriture dans le MAX77705).

Test suivant : débrancher puis rebrancher le câble sous iOS, pour que le MAX77705 refasse sa détection.

**Résultat : réussi.** Environ 150 s après le redémarrage sous iOS (sans doute au rebranchement du câble demandé, à confirmer), le Mac voit « Jesvi IOS » (1209:0001) et `/dev/cu.usbmodem01` apparaît. Dans le journal série (`out/logs/0376-usb-serial.txt`) :
- `bus reset 1`, `connected at high speed` ;
- adresse 9, descripteurs, configuration 1 ;
- `the host opened the port (DTR 1 RTS 1)`.

Le journal du noyau arrive en direct (≈ 1 Mo lu en 8 s) et la console répond : `uptime` → `up 173.888 s`.

Défaut mineur : à la configuration, le pilote affiche `usb> wifi: not on this phone` (rapport Wi-Fi de Jesvi, sans objet ici).
