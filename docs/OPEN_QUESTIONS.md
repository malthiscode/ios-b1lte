# Questions ouvertes

- **Licence du port** : tranchée (D5, `NOTICE.md`). Restent : la licence de `userspace/mesa/hakios-drm/` (aucun en-tête) et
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
