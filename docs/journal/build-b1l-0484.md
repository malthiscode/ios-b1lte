# B1L-0484 : diagnostic de l'affichage et réveils du pilote Metal

Date : 2026-12-05. Source : journal du dépôt privé, repris tel quel.

- Pilote (set v176) : les deux minuteurs posés par tampon de commandes (2 s, 30 s) remplacés par une liste balayée une
  fois par seconde ; les fonctions de fin d'un tampon livrées en un seul passage. Lignes `B2L WAKE` (backboardd) et
  `B2L ZC: B1L-0484` (noyau) toutes les 10 s. Commit 2720e2c, BOOT 4286448c…, flashé avec l'accord du propriétaire.
- Mesuré (Centre de contrôle, curseur de luminosité, par 10 s) :
  - 182–246 commits, 1 balayage par seconde au lieu d'environ 2 minuteurs par commit ;
  - 113–237 flips (11–24 images/s affichées), **tous attendus** : 0,9 à 2,5 s d'attente par 10 s, ~8–10 ms par flip ;
  - **1 seule surface de balayage** allouée par backboardd ; les 2 adresses affichées sont cette surface et la surface
    du noyau (`fSurface`). backboardd tourne donc en double tampon : la condition du triple tampon de 0483 (≥ 3
    surfaces) ne peut jamais être remplie, et l'envoi sans attente avec 2 tampons redonnerait les déchirures ;
  - ~230 notifications vsync par seconde (environ 4 clients à 60 Hz) ;
  - passes : lecture d'une cible en attente jusqu'à 3 616, écriture sur une cible en attente jusqu'à 1 337.
- Gain CPU et chaleur non mesuré (pas de ligne B2L PROF comparable dans cette capture).
