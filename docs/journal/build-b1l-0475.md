# B1L-0475 : set Metal v170, le GPU tient dans SpringBoard

Date : 2026-12-05. Source : journal du dépôt privé, repris tel quel.

- Set iOS v170 (`scripts/build-metal-scion.sh`, Mesa du set v169) installé sur SYSTEM par `scripts/system-add-set.sh`
  (5 blocs de 4 Mio écrits et relus, SYSTEM-OK). Noyau : seuls les noms v169 → v170 changent. BOOT 0474 → 0475
  (5e6bca28…, BOOT-OK). Accord du propriétaire : « Oui, installe v170 ».
- Journal : « B2L SAMPLER: min/mag filter 2/2 drawn as linear » dans SpringBoard et iconservicesagent ; plus aucun
  « unable to allocate sampler state » ni plantage de SpringBoard en 100 s, Control Center ouvert compris.
- Accueil : Calendrier (« Sat 5 »), Horloge (cadran vivant), Notes, Rappels, News, dock : tout est dessiné, plus
  d'icône coupée ni de carré gris. Widgets toujours noirs (extensions introuvables, hors GPU).
- Control Center : il s'ouvre ; les modules sont là, mais il manque toujours des glyphes (lecture/avance/recul,
  haut-parleur du curseur de volume, plusieurs ronds de la rangée du bas) et l'avion reste en traits.
