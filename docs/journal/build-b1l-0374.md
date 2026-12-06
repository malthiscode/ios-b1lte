# B1L-0374 — USB étape 1 : sonde en lecture seule (set v168)

**Demande.** « est ce que un driver usb pour acceder au ios en root est possible si oui ca passe en priorite » puis « Oui, lance l'USB ».

## Références téléchargées (accord du propriétaire)
Dans `~/Developer/s10-port/ref-samsung/k9820-pilotes-a412cfaf/` (LineageOS `android_kernel_samsung_exynos9820`, commit `a412cfaf`) :
- `drivers/phy/samsung/` : `phy-exynos-usbdrd.c/.h`, `phy-exynos-usb3p1.c/.h`, `phy-exynos-usb3p1-reg.h`, `phy-samsung-usb-cal.h` ;
- `drivers/usb/dwc3/dwc3-exynos.c` ;
- `drivers/soc/samsung/cal-if/exynos9820/cmucal-sfr.c` et `cmucal-node.c` : les portes d'horloge, pour ne jamais lire un bloc éteint.

GPL : faits seulement. Pour le code du contrôleur, la référence est Jesvi-iOS (`redwood_exynos990_usb.c`, `redwood_usb_acm.h`, noyau sous APSL 2.0).

## Faits (DTS du S10)
- DWC3 `usb@10C00000` ; PHY `phy@10B00000` (+ 0x10AE0000, 0x10AF0000) ; interruption 0xF1.
- Domaine d'alimentation FSYS0A (PMU 0x15862200) ; PMU USBDRD_PHY_CTRL +0x72C.
- `is_not_vbus_pad = 1` : la présence du câble n'arrive pas au PHY. Il faudra la forcer, comme sur le S20.
- CMU_FSYS0A 0x10A00000 : portes USB31DRD 0x2014..0x2030, Q-channels 0x3000..0x3030.

## Changement
- Nouveau `B2LUsb.h`, appelé une fois depuis le thread batterie (~20 s après le démarrage, après le vibreur). Fichiers modifiés : `B2LCPU.cpp`, `B2LBattery.h` (sauvegardes `.before-0374`).
- **Aucune écriture.** Ordre de lecture :
  1. PMU (toujours allumé) ;
  2. CMU, seulement si FSYS0A est allumé ;
  3. DWC3 et PHY, seulement si les horloges et Q-channels USB sont ouverts.
- Coupure : `b2l_usb=0`.

## Ce qu'on attend du journal
Est-ce que S-Boot laisse l'USB alimenté et avec ses horloges ? Quelle version du DWC3, quel mode, quel état ? Selon la réponse, l'étape 2 allumera ce qui manque (écritures à liste fermée), puis passera en mode device CDC-ACM.

## Flash
Noyau seul, set v168. SYSTEM-OK, BOOT `2aaab364…` relu (BOOT-OK). Commande de redémarrage envoyée.

**Résultat.** Démarrage normal. Journal : `pd fsys0a config 1 status 1 | pmu usbdrd_phy_ctrl 0`, puis « powered off: nothing more read ». **Erreur de ma part** : j'attendais 0xF dans le statut, une valeur inventée. Chez Samsung (`flexpmu_cal_local_exynos9820.h`, `fsys0a_status`), c'est le bit 0 : **FSYS0A est allumé**. PHY_CTRL = 0 : PHY isolé, comme attendu tant que personne ne l'allume. Corrigé en 0375.
