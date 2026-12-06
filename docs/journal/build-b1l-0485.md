# B1L-0485 : cibles DontCare effacées au lieu d'être rechargées

Date : 2026-12-06. Source : journal du dépôt privé, repris tel quel.

- Constat : la plupart des passes sont imposées par CoreAnimation (une cible dessinée puis relue par le flou) ; ce
  qu'on peut réduire, c'est ce que chaque passe lit et écrit en mémoire.
- Pilote + Mesa (set v177, commit 961eacf, BOOT a2d8f40c…, flashé avec l'accord du propriétaire) : une attache en
  `MTLLoadActionDontCare` dont le lot panfrost n'a encore rien dessiné commence par un effacement de tuiles (gratuit)
  au lieu de relire l'image (`panfrost_b2l_dontcare`, pan_job.c). Un lot qui a déjà dessiné garde ses pixels (leçon
  de 0332). `B2L PASSES` donne maintenant les tuiles relues/écrites (nombre, Mpx) et les DontCare effacés.
- Mesuré (Centre de contrôle, curseur de luminosité, même geste qu'en 0484, par 10 s) :
  - 299 à 421 flips (30 à 42 images/s) contre 113 à 237 (11 à 24) en 0484 ;
  - passes : commit 292–382, lecture d'une cible en attente 417–482, écriture 124–144 (environ 2,6 par image,
    contre ~27 en 0484) ;
  - mémoire : 1 810–2 276 Mpx relus et 3 665–4 606 Mpx écrits par 10 s (~6 Mpx relus et ~12 Mpx écrits par image,
    l'écran fait 4,4 Mpx) ; ~400 chargements DontCare effacés par 10 s (pages musique/démarrage) ;
  - l'attente de l'écran reste : 3,4 à 3,7 s par 10 s, ~9 ms par image : c'est maintenant le frein principal.
- Réserve : la baisse des passes est plus forte que ce que les DontCare seuls expliquent ; la scène peut différer un
  peu (page du Centre de contrôle). À confirmer sur d'autres écrans.
