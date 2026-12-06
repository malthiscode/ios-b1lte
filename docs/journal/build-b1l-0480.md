# B1L-0480 à 0482 : les vrais premiers résultats (étape 0 : mesure)

Date : 2026-12-05. Source : journal du dépôt privé, repris tel quel.

- 0479 et 0480 n'avaient jamais tourné : `srctree.py kernel assemble` refusait (arbre resté en 0478), et la sortie
  tronquée le cachait. Le noyau gardait le set v172. 0481 : arbre forcé (seuls les 3 fichiers des commits 0479/0480
  différaient), noyau vérifié (`b2l-metal-v174` dans le binaire). Flashé avec l'accord du propriétaire.
- 0481 : backboardd plante deux fois à l'ouverture du Centre de contrôle (`pan_legalize_format` ←
  `panfrost_batch_add_surface`) : `rwa_texture_view` recopiait la surface de rendu gardée (0480) sans référence.
  Au 3e démarrage, le noyau repasse backboardd au rendu CPU (copies au CPU de 77 ms par image, `phys 0`).
- 0482 (set v175, BOOT bc001773…) : vue = surface à elle. Plus de plantage ; premier démarrage ~1 min sans image
  (compilation des shaders avec la nouvelle bibliothèque).
- Mesures 0482, Centre de contrôle, curseur de luminosité bougé (backboardd, par 10 s) :
  - 42 images/s (53–59 avec des gestes rapides), contre 13–25 avant ;
  - passes : 5 à 23 par image (commit 290–465, lecture d'une cible en attente 977–2610, écriture sur une cible en
    attente 393–931, barrière 20–92) — loin des 195–320 notés en 0385 ;
  - attente du DECON à chaque flip (0479) : 2,1 à 3,8 s sur 10 s, ~8,7 ms par image : le plus gros coût mesuré ;
  - aucune copie CPU, empreinte de backboardd 1 468 Mo (461 Mo sur l'accueil juste après le démarrage).
- Visuel : Horloge sans neige mais sans chiffres ; verre du Centre de contrôle dessiné avec ses bords ; beaucoup de
  glyphes des boutons manquent ; widgets noirs.
