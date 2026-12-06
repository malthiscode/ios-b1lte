# B1L-0477 : copies de surfaces pour backboardd, limite mémoire des démons d'icônes

Date : 2026-12-05. Source : journal du dépôt privé, repris tel quel.

- Noyau seul (set v171 inchangé) ; BOOT 0477 (5347d2d2…, BOOT-OK). Accord du propriétaire : « Oui, flashe ».
- Copies (d'après HakiOS `gpu_client_snapshot` et 02f5fc1e) : backboardd lit une copie des petites surfaces (≤ 1 Mo)
  d'iconservicesagent, SpringBoard et chronod, refaite quand l'image est complète ; `b2l_snap=0` l'annule. Journal :
  24 copies créées, 23 rafraîchissements, 2 gardées pendant un dessin.
- Limite mémoire d'iconservicesagent et chronod portée à 384 Mo à l'ouverture du GPU (`memorystatus_set_memlimits`, 0).
- Résultat :
  - les traits restent sur les icônes dessinées : les copies ne les corrigent pas ; la cause est dans le dessin
    même (iconservicesagent), pas dans la lecture par backboardd ;
  - iconservicesagent dépasse quand même 384 Mo et il est tué deux fois en 2 minutes (raison 7) alors que ses tampons
    Mali ne font que 130 à 180 Mo : sa mémoire grossit ailleurs (pilote, copies de textures). Les icônes disparaissent
    à chaque mort puis reviennent une à une, comme l'a vu le propriétaire ;
  - style transparent : les symboles (masques en niveaux de gris) et les chiffres de l'Horloge manquent, comme les
    glyphes du Control Center.
- Suite : analyse mémoire et vitesse de toute la pile GPU (demandée par le propriétaire), avant le prochain build.
