# B1L-0479 : attente de chaque flip, images non finies sautées, pas de push dans backboardd (set v173)

Date : 2026-12-05. Source : journal du dépôt privé, repris tel quel.

- Set v173 installé (65 s, 5 blocs écrits et relus), BOOT 0479 (22e56efa…, BOOT-OK). Accord du propriétaire :
  « Oui, flashe ».
- Noyau : chaque flip zero-copy attend que le DECON le prenne (20 ms au plus, compteur des retards) ; une image dont
  la tâche GPU n'est pas finie en 100 ms n'est pas montrée (compteur) ; la première copie d'une surface d'icône attend
  son auteur jusqu'à 5 ms. Set v173 : pas de `B2L_PAN_PUSH_ALL` dans backboardd.
- Retour du propriétaire : **aucune différence visible**.
- Mesuré (40 s de journal) : 131 flips en 10 s, **aucun en retard, aucune image sautée** : les déchirures ne viennent
  donc pas de l'ordre des flips, mais du contenu des images. La neige de l'Horloge reste sans push dans backboardd :
  le push n'en est pas (seul) la cause. backboardd : empreinte 1 286 Mo (742 en 0478, page différente : App Library).
  Équité : 1 180 attentes, 1 988 ms. Les surfaces d'icônes (format RGhA, demi-flottants) ne se capturent pas par
  `sshot`.
