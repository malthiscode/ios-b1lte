# B1L-0375 — USB étape 1 bis : sonde en lecture seule, test d'alimentation corrigé (set v168)

**Changement** (`B2LUsb.h`, sauvegarde `.before-0375`) : FSYS0A est considéré allumé si le bit 0 du statut (PMU 0x15862204) vaut 1, comme dans la séquence `fsys0a_status` de Samsung. Toujours aucune écriture. La lecture continue ensuite vers les horloges CMU_FSYS0A, puis vers le DWC3 et le PHY si les horloges sont ouvertes.

Source ajoutée (même accord) : `drivers/soc/samsung/cal-if/exynos9820/flexpmu_cal_local_exynos9820.h`.

## Flash
Noyau seul, set v168. SYSTEM-OK, BOOT `8dd3c448…` relu (BOOT-OK). Commande de redémarrage envoyée.

**Résultat.** Non testé.
