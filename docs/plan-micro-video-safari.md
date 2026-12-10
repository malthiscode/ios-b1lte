# Micro, décodage vidéo matériel et Safari au GPU (iOS 27, S10)

Demande du propriétaire du 9 décembre 2026. Cette page dit ce que le S10 a, ce qu'apportent HakiOS et Scion, et
l'ordre des étapes. Chaque étape sur le téléphone demande l'accord du propriétaire (flash de BOOT ou de SYSTEM).

## 1. Micro

### Ce que le S10 a (DTS `exynos9820-beyond1lte_eur_open_26.dts`)

| Élément | S10 | Source |
|---|---|---|
| Codec | Cirrus CS47L93 (`cirrus,cs47l93`) sur `spi@10470000` (fragment 79, SPI2), CS sur `gpp0-7` fonction 2, reset `gpg1-0` | DTS l. 5970-6010 |
| Micro principal | numérique, DMIC1 sur IN3L, alimenté par MICBIAS1A | `samsung,routing` : `"DMIC1", "MICBIAS1A", "IN3L", "DMIC1"` |
| Second micro | DMIC2 sur IN4L, MICBIAS1B | même ligne |
| Micro du casque | IN1BL, MICBIAS2A | même ligne |
| Alimentations | AVDD, DBVDD1, CPVDD1 : LDO17M `vdd_pmic_codec_1p8` (toujours allumé) ; DCVDD, CPVDD2 : LDO18M `vdd_codec_1p2`, 1,2 V, pas toujours allumé | DTS l. 5595-5614 |
| PMIC | S2MPS19, via ACPM : canal IPC 2, canal speedy 0 | DTS l. 5268-5271 |
| Horloges du codec | `cirrus,fll1-refclk` MCLK1 26 MHz, sysclk 98,304 MHz | DTS l. 1650-1656 |
| Lien codec-ABOX | UAIF0 en I2S, vers l'AIF1 du codec | DTS l. 1995-2005 |
| MICVDD | 3,0 V | DTS l. 6062 |

Le S9 de Scion a exactement la même topologie : DMIC1 sur IN3L, MICBIAS1A, UAIF0 vers AIF1, enregistrement par WDMA1.

### Ce qu'on reprend

- `Scion-Project/hackios-xnu-kernel`, `drivers/audio/codec/hakios.cs47l93.c` : les étapes du codec (alimentation,
  identifiant, FLL, horloge système, MICVDD, MICBIAS1/1A, IN3L, AIF1), registre par registre.
- Le même dépôt, `drivers/audio/abox/hakios.exynos_abox.c`, `abox_mic=1` : UAIF0 et WDMA1, puis `/dev/hakios-mic`.
- Le plug-in audio v3 (`userland/hakios-audio`) lit déjà `/dev/hakios-mic` et annonce les quatre canaux d'iOS 27.

### Ce qui manque chez nous

- Un accès au PMIC par ACPM : `platform/s10/kernel/B2LACPM.h` ne fait que le DVFS (canal 5). Il faut le canal 2 pour
  allumer LDO18M. Le modèle : `hakios.exynos_acpm.c` de Scion.
- Un SPI : aucun pilote SPI dans le noyau. Le plus sûr est de piloter les broches à la main, comme pour l'I2C des
  amplis (B1L-0211). Les broches de SPI2 hors CS (`gpp0-4..6`) sont à vérifier : le DTS de la carte ne les nomme pas
  (le `.dtsi` du SoC manque). → `docs/OPEN_QUESTIONS.md`.
- UAIF0 et WDMA côté ABOX : `drivers/audio/B2LAudio.h` ne fait qu'UAIF1 et RDMA0.

### Étapes (boot-arg `b2l_mic=N`, désactivé par défaut)

1. Lecture seule : PMU, CMU_PERIC0, broches `gpp0` et `gpg1`, état de LDO17M et LDO18M.
2. LDO18M allumé, reset relâché, identifiant du codec lu par SPI (0x6364 attendu pour un CS47L93 / CS47L92).
3. FLL1 et horloge système à 48 kHz.
4. MICVDD, MICBIAS1/1A, IN3L : niveau du micro dans le journal, une ligne par seconde.
5. AIF1 esclave, UAIF0 maître, WDMA1 dans un anneau : quelques secondes enregistrées et envoyées au Mac.
6. `/dev/hakios-mic` pour iOS.

## 2. Décodage vidéo matériel

- Scion a un pilote MFC pour l'Exynos 9810 (`drivers/media/mfc/hakios.exynos_mfc.c`, 1365 lignes) et un pont vers
  VideoToolbox (`userland/src/mfc_vt.m`, `mfc_decoder.c`).
- Le S10 a un 9820 : MFC d'une autre version. Le nœud MFC n'est pas dans le DTS de la carte, il faut l'adresse, les
  horloges, le domaine d'alimentation et le firmware MFC d'Android.
- Après le micro.

## 3. Safari au GPU

- Le plug-in Metal refuse le GPU à `com.apple.WebKit.GPU` depuis B1L-0294 : les pages sortaient blanches.
- Rien de prêt chez HakiOS ni chez Scion. Première étape : `b2l_gpu_all=1` pour revoir le défaut, le corriger, puis
  rendre le GPU à WebKit.

## B1L-0496 (première fournée)

- Micro : `drivers/audio/B2LMic.h`, boot-arg `b2l_mic` (2 par défaut). Étape 1 en lecture seule ; étape 2 allume LDO18M
  par ACPM si besoin (`b2l_pmic_rw` dans `B2LCPU.cpp`), relâche le reset, lit l'identifiant du codec par SPI piloté à
  la main, puis remet tout comme avant. Les registres viennent des sources Samsung du 9820 (LineageOS).
- Vidéo : `drivers/media/B2LMfc.h`, boot-arg `b2l_mfc` (1 par défaut) : état du domaine `pd-mfc` seulement.
  `b2l_mfc=2` lit aussi les registres de version si le domaine est allumé.
- Safari : Metal v182 rend le GPU à `com.apple.WebKit.GPU` (`b2l_gpu_webkit=0` le retire) et envoie dans le journal
  les shaders `path_*` de SpringBoard (icônes du Centre de contrôle).

### Résultats de 0496 (journal `out/logs/kernel-0496-ios27.log`)

- Micro, étape 1 : S-Boot laisse `gpp0` en entrée (fonction 0, pas SPI), le codec en reset (`gpg1-0` bas) et LDO18M
  éteint (L18CTRL 0x28 : 1,2 V réglé, enable 0).
- Micro, étape 2 : LDO18M allumé, reset relâché, le registre 0 répond **0x6371** (CS47L92/93), le registre 1 0x0001.
  Les broches du SPI piloté à la main sont donc les bonnes. Tout a été remis comme avant.
- MFC : `pd-mfc` conf=1 status=1. Le test « allumé » de `B2LMfc.h` vient du S9 ([3:0] = 0xF) et dit « off » ; sur le
  9820, B2LAudio.h lit le bit 0 seul pour `pd-aud`. À trancher avant `b2l_mfc=2` (une lecture d'un bloc sans horloge
  peut bloquer le bus).
- Icônes : les shaders `path_*` de SpringBoard sont arrivés par la console. `path_interior_fragment` écrit
  (0, ±1 selon `front_facing`) dans la cible 1, `path_distance_fragment` (0, couverture du bord). Le correctif du sens
  des faces est dans 0497 / Metal v183.

### Icônes après 0497 (propriétaire : « Toujours pas réglé »)

Le jeu v183 est bien chargé (noyau et bundle `B2LMetalv183`), le sens des faces n'était donc pas la seule cause.
Ce que disent les `B2L PIPESHAPE` de SpringBoard et d'iconservicesagent pour les deux passes :

| Passe | Cible 1 | Mélange | Masque | Opération |
|---|---|---|---|---|
| `path_interior_fragment` | format 105 (RG32Float) | oui, 1/1 | 4 (vert seul) | addition (0) |
| `path_distance_fragment` | format 105 (RG32Float) | oui, 1/1 | 4 (vert seul) | max (4) |

Le remplissage est donc la somme des ±1 dans le canal vert d'une cible RG32Float, et le bord un max dans le même canal.
Panfrost ne mélange aucun format flottant en matériel (`panfrost_blendable_formats` n'en a pas) : il passe par un
« blend shader » qui relit la cible. C'est la piste suivante : vérifier sur le téléphone, avec un dessin de test
(`metal_drv_test.m`), qu'une addition dans RG32Float avec le masque vert donne bien la somme. Non vérifié.

### B1L-0498 (flashé, pas encore démarré)

RG32Float est stocké en RG16Float (`pixel_format()` d'`air_metal.c`, boot-arg `b2l_rg32f=1` pour revenir), Metal v184,
noyau 0498. SYSTEM et BOOT flashés et relus, téléphone laissé sous TWRP. Journal de 0497 : `out/logs/kernel-0497-ios27.log`.

### Icônes après 0498 (propriétaire : « toujours »)

Ni le sens des faces (0497) ni RG16Float (0498) ne remplissent les symboles. Les shaders de RenderBox sont lisibles dans
l'IPSW (`OS.dmg`, `RenderBox.framework/default.metallib`, jamais commité). Une icône se fait en trois passes :
`path_interior` (somme des ±1 dans le vert de la cible 1), `path_distance` (max du bord), puis
`accumulator_color_fragment`, qui relit la cible 1 par framebuffer fetch. Dans `accumulator_shape` (mode 2) :
`floor(y)` est le nombre d'enroulements, testé par `air.convert.u.i1.f.f32` (≠ 0, que notre `air_intrinsics.c`
traduit bien) ; `fract(y)` est la couverture du bord. Le signe des enroulements ne compte donc pas, et les deux
correctifs n'y pouvaient rien. Restent à mesurer sur le téléphone : que la passe `path_interior` (triangles instanciés,
masque vert, addition) écrit bien dans la cible 1, et ce que le framebuffer fetch de la cible 1 relit.

### Mesure de 0499 (`B2L COV`, Metal v185)

Après un redémarrage de SpringBoard et l'ouverture du Centre de contrôle, pour chaque forme (cibles 844x299 et 689x298,
en RG16Float) :

| Moment | Pixels non nuls | Pixels ≥ 0,99 | Min | Max |
|---|---|---|---|---|
| avant `path_distance` | 0 | 0 | 0 | 0 |
| après `path_distance` | 237 120 | 0 | 0,0039 | 0,5 |
| après `path_interior` | 237 120 | 121 886 | 0,0039 | 1,5 |
| après `accumulator_color` | 0 | 0 | 0 | 0 |

La couverture est juste avant la dernière passe : bord entre 0 et 0,5, intérieur 1 à 1,5. La passe
`accumulator_color_fragment` la relit puis la remet à 0 (attendu). Dans `accumulator_shape`, tous les modes donnent 1
pour une couverture de 1 : si l'intérieur sort vide, la faute est dans ce que cette passe relit (framebuffer fetch de la
cible 1) ou dans `composite`. Les lignes ne disent pas quel processus dessine ; les icônes du Centre de contrôle passent
peut-être par iconservicesagent (`accumulator_coverage_fragment`). Prochaine mesure : la couleur écrite par
l'accumulateur (cible 0) aux pixels intérieurs et aux pixels de bord, avec le nom du processus.
