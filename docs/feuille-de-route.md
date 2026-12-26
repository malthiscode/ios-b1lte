# Feuille de route iOS 27 sur le Galaxy S10 (à partir du 11 décembre 2026)

État de chaque fonction du téléphone, tenu à jour : [etat-ios-s10.md](etat-ios-s10.md).

Le fil directeur : un chantier à la fois, dans cet ordre. Les tâches d'un même chantier vont ensemble parce qu'elles
touchent le même matériel ou le même code, et se testent dans le même essai. Chaque étape est un build, flashé
avec l'accord du propriétaire ; un chantier est fini quand le propriétaire l'a vu marcher sur le téléphone.

Les durées sont des estimations, à revoir à chaque mesure.

| # | Chantier | Contient | Pourquoi à ce rang | Estimation |
|---|---|---|---|---|
| 1 | GPU : vitesse et mémoire | fréquence réelle, fuite de backboardd, attentes du pilote | tout l'affichage en dépend | 2 à 5 jours |
| 2 | GPU : rendu correct | icônes en contour, Safari sur GPU, Calendrier noir | même pilote, mêmes traces | 2 à 5 jours |
| 3 | Pilotes GPU iOS 27 | notre pilote natif mis à jour d'après Scion iOS 27, plus un pilote PanVK, au choix | remplace le pilote actuel | 3 à 5 semaines |
| 4 | Lampe et vibreur dans iOS | lampe torche, haptique iOS 27 | pilotes noyau déjà là, il manque le lien à iOS | 2 à 4 jours |
| 5 | Capteurs | rotation, accéléromètre, gyroscope, lumière, luminosité auto | un seul hub de capteurs (SSP) | 1 à 2 semaines |
| 6 | Affichage | taille de l'interface (440 points), agrandissement par le DECON | indépendant, gros confort | 1 à 3 jours |
| 7 | Micro | étapes 3 à 6 du plan micro | codec déjà joint | 3 à 6 jours |
| 8 | Média | appareil photo, décodage vidéo matériel (MFC) | même chaîne ISP/IOMMU, même service iOS | 3 à 6 semaines |
| 9 | Modem | SIM, données mobiles, appels, SMS | le plus gros, le moins documenté | plusieurs semaines |
| — | Applications | Météo, App Store, Bourse, téléchargements Safari, captures d'écran | au fil de l'eau, entre deux chantiers | — |

## Pilote GPU natif : complet et rapide (depuis le 23 décembre 2026)

But : 60 images par seconde avec de la marge, et un rendu fidèle. Mesuré au départ sur `boot-hw18`, juste après un
démarrage : GPU occupé 24 à 43 % du temps, 28 à 56 images par seconde, 5,7 à 11 ms par image dans le pilote d'affichage.

- [ ] Rendu juste d'abord : tâches ratées du GPU, horloge, traits des widgets.
- [ ] Tout ce que le pilote annonce à Metal est fait et testé, ou n'est plus annoncé (4 échantillons, passes sans couleur...).
- [ ] Shaders : tous ceux connus préparés d'avance ; code plus court pour les plus coûteux.
- [ ] Liquid Glass : moins de passes et de copies, image identique.
- [ ] Noyau et processeur : chemin d'affichage, envois groupés au GPU, attentes par interruption.
- [ ] Icônes dessinées par le GPU, sans dépasser la limite de mémoire.

## 1. GPU : vitesse et mémoire (en cours : 0503)

- [ ] Lire la vraie fréquence du G76 (compteur de cycles du GPU, registres CMU du 9820 à 0x18400000).
- [ ] Si elle est basse : la régler par ACPM (cal_id G3D) ou par le CMU, vérifier au compteur, mesurer la fluidité.
- [ ] Mémoire de backboardd (250 Mo → 2 Go) : lire le rapport B2L MEM (objets vivants, malloc), trouver ce qui
      s'accumule, le libérer.
- [ ] Attentes du pilote : le verrou du pilote Metal (819 ms d'attente en 10 s), les envois jusqu'à 144 ms.
- [ ] Mesure avant/après : images par seconde sur l'écran d'accueil, le Centre de contrôle, une app.

## 2. GPU : rendu correct

- [ ] Icônes : lire la trace des dessins de la Calculatrice (0503), trouver où l'intérieur se perd, corriger.
- [ ] Safari sur GPU (`b2l_gpu_webkit`) : pages blanches ou pas, corriger le défaut.
- [ ] Calendrier noir : trace du même genre sur MobileCal.

## 3. Pilotes GPU iOS 27 (dans `ios-27`, pas de branche séparée)

Décision du propriétaire (11 décembre) : le pilote actuel (Gallium/panfrost, issu du pilote iOS 16.5 de Scion) n'est
pas gardé tel quel. Deux pilotes, choisis par un boot-arg :

- **Natif** : notre pilote mis à jour d'après le travail iOS 27 de Scion (`mali-metal`, Metal directement sur le
  Mali, sans couche de traduction ; par défaut chez eux pour backboardd depuis le 10 décembre). Il vise le G72
  (Bifrost v6) ; le S10 a un G76 (v7) : encodage des tâches, formats, tuiles à adapter.
- **PanVK** : Metal sur Vulkan (metal2vulkan, leurs patchs) au-dessus de PanVK (Mesa 26.2.6), avec la couche entre
  Mesa et notre service Mali (comme leur `starbite-drm`).

- [ ] Relever ce que `mali-metal` attend du noyau (leur service Mali iOS 27) et l'écart avec notre HakiosMali.
- [ ] Pilote natif : porter `mali-metal` sur le G76, le brancher à notre plug-in Metal, backboardd d'abord.
- [ ] Pilote PanVK : Mesa 26.2.6 PanVK pour iOS, la couche vers HakiosMali, metal2vulkan.
- [ ] Un boot-arg choisit le pilote (natif ou PanVK) ; les deux jeux dans SYSTEM ; repli sûr si un pilote échoue.
- [ ] Mesures : fluidité, mémoire de backboardd, icônes, Safari, comparées entre les deux.
- [ ] Licences : garder le code GPL/LGPL à part du code BSD.

Conséquence pour les chantiers 1 et 2 : ce qui est noyau (fréquence du GPU, carte d'adresses) reste utile ; les
corrections propres au pilote actuel (icônes, verrou, fuite côté pilote) ne valent que si elles se retrouvent dans
le nouveau. Elles sont donc limitées au diagnostic, qui servira à vérifier les nouveaux pilotes.

## Ordre voulu après le micro (propriétaire, 12 décembre 2026)

Le pilote GPU s'arrête là pour l'instant (« le driver marche correctement maintenant »). Après le micro, dans cet
ordre ; il remplace l'ordre du tableau pour ces chantiers :

1. **Appareil photo principal et lampe torche** (ensemble : iOS allume la torche par le service de l'appareil photo,
   `cameracaptured`).
2. Les autres appareils : téléobjectif, grand-angle, puis la caméra frontale.
3. **Haptique** : les vibrations d'iOS 27 vers `/dev/hakios-haptic`.
4. **Rotation** (accéléromètre, gyroscope), puis les autres capteurs (lumière et luminosité auto, proximité...).
5. **Code de verrouillage** (pouvoir en mettre un) et **Dynamic Island**.
6. **Données mobiles** (modem, SIM : chantier 9).
7. **Lecteur de carte SD**.
8. **USB au choix** : mode diagnostic (la console actuelle) ou mode classique, comme un iPhone branché, pour
   voir les fichiers depuis le PC. Le choix dans une app du téléphone, et un réglage du mode par défaut au
   démarrage ; on peut passer de l'un à l'autre sans redémarrer.
9. **Partition data réellement utilisable** : photos enregistrées, téléchargements de Safari, fichiers gardés.
   Va avec le point 8 (l'accès aux fichiers depuis le PC en dépend).

Référence à étudier pour chacun : **Jesvi-iOS** (github.com/jesvi-eulah/Jesvi-iOS), iOS 16.5 sur les Galaxy
Exynos 990 (S20 d'abord) : noyau, chargeur, userland. Le 990 est le successeur du 9820 : regarder comment ils ont
fait l'appareil photo, les capteurs, l'USB, la partition data, le modem.

## 4. Lampe et vibreur dans iOS

- [x] Lampe torche : `/dev/hakios-torch` dans le noyau (S2MPB02, B1L-0356) (0518) ; bouton du Centre de contrôle
      présent (0518, `/product/camera` flash) et qui allume la LED (0519, vérifié sur le téléphone).
- [x] Bibliothèque injectée dans `cameracaptured` : `cam.dylib` de Scion (`userland/camera27`), le niveau de torche
      va au noyau (0519, vérifié).
- [ ] Réglage de l'intensité (40 à 100 mA selon le niveau iOS) et plus d'extinction au bout de 30 s (0520, à essayer).
- [ ] Haptique : trouver le chemin qu'iOS 27 utilise (l'« Actuator » du plug-in audio n'est jamais démarré), le
      brancher sur `/dev/hakios-haptic`.
- [ ] Essai : bouton lampe du Centre de contrôle, interrupteurs des Réglages, clavier.

## 5. Capteurs (hub SSP)

- [ ] Relever le hub de capteurs du S10 dans le device tree de Samsung (SSP, capteurs exacts, bus, firmware).
- [ ] Porter le pilote SSP de Scion (S9) ; lire accéléromètre et gyroscope dans le journal.
- [ ] Les présenter à iOS (HID ou service attendu par `locationd`/CoreMotion) : rotation de l'écran.
- [ ] Capteur de lumière ambiante, relié à CoreBrightness : luminosité automatique.

## 6. Affichage

- [ ] Agrandissement par le contrôleur d'affichage (plan DECON), zero-copy gardé.
- [ ] Taille logique 1320 x 2787 (440 points) dans le chargeur ; vérifier la taille des éléments.

## 7. Micro

- [x] Étapes 3 à 5 : horloges du codec (FLL1 verrouillée), micro alimenté, IN3L allumé, AIF1 prêt (0515).
- [ ] Étape 6 : `/dev/hakios-mic` (UAIF0 maître, WDMA1 dans un anneau) : 0516. L'extension TCC du micro est
      donnée depuis 0517, mais Dictaphone n'ouvre toujours pas le micro (iOS démarre la sortie puis s'arrête) ; le
      journal du plug-in garde les vraies erreurs depuis 0517 pour trouver la cause.

## 8. Média

- [x] App Appareil photo visible (0518, `/arm-io/isp` dans le device tree).
- [x] L'appareil dans `cameracaptured` : `cam.dylib` de Scion, deux flux (arrière, avant) créés (0519).
- [x] `/dev/hakios-camera` donne une mire de test (0519) ; le pipeline de capture tourne (0521 : profil D94 allégé,
      `cameracaptured` dans `mtl2-clients`, alignement d'affichage en dictionnaire, préchargement des shaders sauté).
      La mire s'affiche dans le viseur (0522, saccadée) : le stitcher plafonnait son agrandissement à la limite du
      scaler `AppleM2ScalerCSCDriver`, absent sur iOS (zone source 0x0) ; le scaler CPU de Scion (MIT-0) le remplace.
- [ ] Le vrai capteur S5K2L4 dans `/dev/hakios-camera` (CSIS0, D-PHY, WDMA, RAW10) : écrit (B1L-0523,
      `drivers/camera/B2LCamStream.h`, d'après le pilote 9810 de Scion, valeurs du 9820 tirées de LineageOS). Sur le
      téléphone (0526) : 37 images de suite en mémoire, sans erreur, une fois le bus ISPPRE à sa vitesse maximale (trouvé
      au plus lent, CSIS0 débordait, comme Scion sur le S9) ; ISPPRE utilisé tel que trouvé, anneau réservé au démarrage.
      **L'image du capteur s'affiche dans le viseur de l'Appareil photo (caméra arrière, 0526)** ; l'exposition automatique
      de la bibliothèque règle le capteur (jusqu'à 37,9 ms, gain 16x). Environ 48 ms de CPU par image (lecture 4 ms,
      statistiques 5 ms, images 38 ms). Reste : couleurs à vérifier, le flux activé par défaut, `cameracaptured` relancé
      au passage avant/arrière (PID 522 puis 597, cause non vue). `b2l_camstream=1` (noyau construit avec les tables) : la première lecture allume le capteur, le domaine
      ISPPRE, la D-PHY et CSIS0, et donne ses images 2016x1512 au format RWFRAME1 ; sans le boot-arg, la mire.
- [ ] Mise au point de la caméra arrière : moteur AK7374 (0x0C sur gpc0-6/7, alimenté par VDDAF_COMMON_CAM avec le
      capteur) écrit (B1L-0527, `drivers/camera/B2LCamFocus.h`), pas encore essayé. Les images portent la position de
      l'objectif, donc l'autofocus par contraste de `camera_device.c` (continu, le toucher balaie) tourne et la règle par
      `HAKIOS_CAMERA_FOCUS` ; objectif ramené doucement à l'infini puis en veille avant la coupure. `b2l_camfocus=0` l'éteint.
- [ ] Capteur arrière S5K2L4 (I2C0 adresse 0x10, MCLK0, reset gpg2-6, CSIS0) : alimentation et identifiant d'abord,
      puis un flux RAW10 dans `/dev/hakios-camera` à la place de la mire. Faits relevés : `exynos9820-beyond1lte_camera.dtsi`,
      `fimc-is-device-module-2l4.c` (LineageOS). Ensuite la caméra avant S5K3J1 (I2C4), puis 3M3 (télé) et 3P9.
- [ ] Les trois capteurs arrière répondent (0521) : S5K2L4 id 0x20C4, S5K3M3 id 0x30D3, S5K3P9 id 0x3109.
      `b2l_camsensor=1` allume chacun
      dans l'ordre de Samsung (S2MPB03, S2MPB02, MCLK, reset), lit son identifiant et l'éteint ; `=2` écrit aussi ses
      tables (mode d'aperçu : 2L4 et 3M3 2016x1512 à 30, 3P9 2304x1728 à 60, quatre voies chacun, CSIS0/2/1).
      Les tables sont faites au build par `tools/host/mk-camsensor-setfiles.py` (jamais commitées). Reste : CSIS, DMA,
      le flux dans `/dev/hakios-camera`.
- [x] Scaler matériel MSCL du 9820 pour `AppleM2ScalerCSCDriver` (0529, `drivers/media/B2LMscl.h`) : NV12 8 bits, même
      format, sans rotation, destination entière, 4x en réduction au plus ; tampons contigus sous 4 Go réservés au
      démarrage, SysMMU G2D2 en contournement. Sur le téléphone : 1440x1920 vers 720x960 en 2,6 ms (CPU : 27 ms en 0528,
      80 ms en 0526), 720x960 vers 368x480 en 1 ms (12 ms). Le reste au CPU. Reste : écrire directement dans les
      surfaces (SysMMU) au lieu des copies, les couleurs à vérifier à l'oeil. En attendant, le scaler CPU accéléré (0527) :
      ses deux transferts par image de l'aperçu prenaient 80 + 14 ms sur le téléphone (0526), 4,7 fois moins sur le
      Mac avec les positions des taps calculées une fois par colonne et par ligne (même résultat au bit près). Sur le
      téléphone (0528, avec la luminance réduite de moitié en moyenne directe de 4 pixels) : 27 + 12 ms au lieu de 80 + 14.
- [x] Débruitage de l'aperçu (0526, bibliothèque) : couleur moyennée sur 3x3 cellules, vert lissé selon le gain.
- [ ] ISP matériel du 9820 (fimc-is : 3AA, ISP, MCSC) à la place du dématriçage CPU de `camera_isp.c` :
      firmware de l'ISP, setfiles, SysMMU ISPPRE/ISPLP/ISPHQ.
- [ ] Décodage vidéo : bloc MFC du 9820 (état d'alimentation à corriger), firmware, IOMMU, décodage, VideoToolbox.

## 9. Modem

- [ ] Relever le modem du S10 (Shannon, interface CP, firmware) et ce que Scion a pour le S9.
- [ ] Démarrage du modem, puis SIM, puis données, puis appels et SMS, chacun vers le service iOS qu'il attend.

## 10. Veille, chauffe et économie (propriétaire, 12 décembre 2026)

- [ ] Vraie veille écran éteint : aujourd'hui iOS assombrit seulement l'écran, il ne l'éteint jamais. Couper le
      panneau et le rétroéclairage (DECON, DSI), puis laisser les cœurs dormir ; réveil par le bouton.
- [ ] Chauffe : mesurer températures et fréquences (CPU, GPU) au repos et en usage, trouver ce qui tourne pour rien.
- [ ] Optimisations CPU : régulation de fréquence et mise en veille des cœurs (DVFS, idle) ; relever ce que Scion a
      fait pour le S9.
- [ ] Services inutiles sur ce téléphone : relever ceux que Scion a enlevés ou désactivés pour le S9, mesurer ceux qui
      consomment du CPU ici (journal, `uiperf`), les couper s'ils ne servent pas.

## 11. Composants du fork oosexgang (propriétaire, 12 décembre 2026)

Le fork `oosexgang/hakios-xnu-kernel`, branche `common`, dossier `components/` : `apple-id`, `audio`,
`brightness`, `camera`, `island`, `location`, `sep`, `statusbar`, `tweaks`, `wallpaper`. Leurs téléphones se disent
iPhone 11 (`iPhone12,1`, profils N104) ; nous restons D94, chaque composant est donc à adapter, pas à copier.

- [ ] `camera` : son `camera_device.c` a des correctifs que le nôtre n'a pas (fuite du réglage capteur à chaque
      démarrage, EIO du noyau traité comme définitif, zoom ou fenêtre de mise au point NaN bornés, test hôte).
- [ ] `apple-id`, `location`, `sep` : relever ce qu'ils débloquent et ce qu'ils demandent au noyau.
- [ ] `island`, `statusbar`, `wallpaper`, `brightness` : interface (Dynamic Island du point 5, luminosité auto).
- [ ] `audio`, `tweaks` : comparer avec nos plug-ins.

## Applications (au fil de l'eau)

- [ ] Météo : capture pendant l'ouverture ; les données exigent FairPlay (HakiOS : pas contournable).
- [ ] App Store, Bourse : chargement infini. Téléchargements Safari. Captures d'écran absentes de Photos.

## Portage HakiOS (branche `hakios-s10` de `~/Developer/s10-port/hakios-s10`, à part de ce dépôt)

Notre Mu UEFI, le loader et le noyau HakiOS d'oosexgang, identité iPhone12,1, iOS 27.2 sur `userdata`.

- [x] 7 cœurs sur 8 démarrés (le 2e A55 partage le MPIDR 0x100 d'un M4).
- [x] Racine APFS iOS 27.2 sur `userdata` (sda34), lue par le noyau via le loader resté sur le cœur 0.
- [x] libignition passe avec `restore=1` (le noyau masque `rd=md0` ; sans, il cherche un volume Preboot).
- [x] `ldapr` émulé (les M4 n'ont pas RCPC) ; journal de panique dans `dqmdbg` (sda22), lisible depuis TWRP.
- [x] Programmes de `/hakios` signés ad hoc (launchd refuse un binaire non « plateforme »).
- [x] Écran de verrouillage de SpringBoard affiché (20 décembre 2026), GPU coupé.
- [x] Toucher multitouch : pilote `sec_ts.c` (HSI2C 0x104b0000), le minuteur de B2LTouchDxe coupé dans le Mu de HakiOS.
- [x] Mali-G76 MP12 démarré sous HakiOS (`mali=9`, `drivers/board/mali.c`), service `HakiosMali` porté (`BoardMali.cpp`) ;
      mmtest : clear et triangle identiques à la référence, 0 faute.
- [x] Écran de verrouillage dessiné par le GPU (20 décembre 2026) : backboardd sur `mali-metal` (Scion),
      le bundle StarbiteMetal réétiqueté arm64e (backboardd est arm64e, les cœurs n'ont pas de PAC),
      backboardd inscrit dans `/var/local/mtl2-clients` et `mtl2-native`.
- [x] Fond d'écran affiché (21 décembre 2026) avec `poster_collections=1`, vu par le propriétaire sur boot-hw4.
- [x] `mali-metal` dessine avec profondeur et stencil dans la mémoire de tuile (testé sur le GPU, 0 pixel faux) : le refus
      faisait tourner sans fin un fil de SpringBoard. Gain au déverrouillage pas encore mesuré.
- [ ] Heure de l'écran de verrouillage : toujours absente sur boot-hw4.
- [ ] Cache de shaders persistant : CoreAnimation recompile 24 shaders (24 s) à chaque démarrage (`/var` en RAM).
- [ ] `cameracaptured` qui plantait en boucle (préchargement des shaders de capture) : corrigé dans
      `libhakios-capture.dylib`, pas encore démarré sur le téléphone.
- [ ] Lampe torche (`torch=3 s10_torch=1`) : pilote porté de l'ancien noyau, pas encore essayé.
- [ ] Caméra arrière S5K2L4 (`cam=5 s10_cam=2`, tables Samsung dans `fw/camera-s5k2l4.s10`) : aperçu en direct dans
      l'app le 26 décembre 2026 (`boot-hw41`), flou et lent. À faire : mise au point (`s10_cam_focus=1`, jamais essayée),
      plus de réemballage RAW10 dans le noyau (21,5 ms par image), aperçu en NEON, plantage de l'app, photo.
- [ ] Plus tard, quand la caméra sera fluide (propriétaire, 26 décembre 2026) : l'ISP du 9820 par la bibliothèque DDK
      fermée de Samsung, pour la qualité photo ; 4 à 8 semaines estimées, sans garantie, jamais commitée. Étude :
      `hakios-s10/Documentation/OPEN_QUESTIONS-isp.md`.
- [ ] Boutons, rétroéclairage (`buttons=0 backlight=0` pour l'instant).
- [ ] Rendu : iOS dessine en 828 x 1792 (iPhone 11, 2x), mis à l'échelle par le processeur (bilinéaire) sur 1440 x 3040.
- [ ] USB du loader : les commandes fastboot restent sans réponse.
- [ ] `ldapr` → `ldar` dans le cache (pacstrip) : 164 776 occurrences, chacune une exception aujourd'hui.
- [ ] Instructions absentes des cœurs du S10 et non émulées : FCMA (25 270, BLAS), FHM (4 524, Vision),
      SHA3/SHA512 (1 228), BF16 (1 200), I8MM (693), CSSC (242) ; à émuler si une trace montre qu'elles tournent.
