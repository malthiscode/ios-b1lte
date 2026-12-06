# B1L-0473 : loader nettoyé testé sur le téléphone

Date : 2026-12-05. Source : journal du dépôt privé, repris tel quel.

- Le firmware Mu se reconstruit depuis le dépôt : `SUBMODULES=` dans `boot/firmware/mu/UPSTREAM` (Binaries, Common/Mu,
  Mu_OEM_Sample, Silicium-ACPI, openssl). Témoin avec l'ancien loader : 63 modules sur 64 identiques à ceux de la 0472 ;
  le dernier (SmBiosTableDxe) ne diffère que par la date de build.
- Image 0473 = 0472 (mêmes noyaux iOS et macOS, même OS par défaut) avec seulement le nouveau loader.
  BOOT avant flash = 0472 (134217c0…), relue après flash = 9418fc50… (BOOT-OK). Accord du propriétaire : « Oui, flashe ».
- Résultat : port USB série 75 s après le redémarrage, iOS jusqu'à l'interface (SpringBoard, Réglages, Wi-Fi, batterie),
  aucune panique dans 60 s de journal. macOS non testé.
- Retour arrière possible : l'image de la 0472.
