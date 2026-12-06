# B1L-0476 : set v171, compteurs d'usage des surfaces, attente au verrou

Date : 2026-12-05. Source : journal du dépôt privé, repris tel quel.

- Set v171 installé sur SYSTEM (6 blocs de 4 Mio écrits et relus) ; BOOT 0476 (59ef0127…, BOOT-OK). Accord du
  propriétaire : « Oui, flashe ».
- Noyau : compteurs d'usage des IOSurface (page d'état +0x18, pièges 0/1), verrou qui attend la tâche GPU de la
  surface (500 ms), nouvelles tentatives d'allocation Mali ; pilote : lignes « B2L SWIZZLE ».
- Résultat : démarrage sans plantage, mais aucune différence visuelle (traits sur les icônes, icônes vivantes
  tardives). Aucune ligne « lock … without its GPU job », « made after waits » ni « SWIZZLE » dans 150 s de journal.
- Style d'icônes transparent : iconservicesagent tué par jetsam (raison 7, limite par processus) avec ~150 Mo de
  tampons Mali ; ses dernières images sont vides (tout à zéro) : icônes vides, 2 ou 3 dessinées.
- `scripts/system-add-set.sh` passe aux empreintes par bloc (le téléphone hache SYSTEM sur 8 cœurs, seuls les blocs
  changés sont lus), d'après `b1l-tools/system-add-fast.sh`. Pas encore mesuré.
