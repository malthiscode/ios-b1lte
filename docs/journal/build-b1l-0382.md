# B1L-0382 — UI perf : les images vraiment affichées (set v168)

## But
Le test UI perf de B2L Diag ([ui-perf.md](ui-perf.md)) mesurait les images par seconde avec le CADisplayLink de l'app. Ce compteur dit quand l'app a dessiné, pas ce que l'écran a montré : 52 à 60 i/s côté app, alors que le noyau ne comptait qu'environ 11 à 38 swaps par seconde dans les phases en verre. Le propriétaire a choisi « Build vraies images ».

## Changement
- **Noyau** : `b2l_usb_tools.c` ajoute la sysctl `kern.redwood.b2l_fb_swaps`, en lecture seule et lisible par tous. Elle donne le nombre d'appels « swap end » du serveur de rendu à B2LFramebuffer depuis le démarrage, le compteur déjà suivi par `B2L PROF` (B1L-0113). Sauvegarde : `.before-0382`.
- **B2L Diag** : chaque phase de UI perf lit cette sysctl au début et à la fin. La ligne de résultat devient `phase : écran X i/s, app Y i/s, …`. Sur un noyau plus ancien, elle affiche « écran ? ». Sauvegarde : `main.m.before-0382`.

## Résultat
BOOT-OK (relu `0024793b…`), SYSTEM-OK. Le téléphone a été redémarré vers iOS par adb, puis le câble rebranché par le propriétaire.
- La sysctl est lisible par l'app. La console noyau ne peut pas la lire (`EPERM: not marked CTLFLAG_KERN`), ce qui est normal : elle est faite pour le userspace.
- UI perf (`out/logs/uiperf-20261127-191101.txt`), images par seconde de l'écran et de l'app :

| Phase | écran | app | backboardd |
|---|---|---|---|
| repos | 19,2 | 50,4 | 33 % |
| liste | 58,3 | 60,0 | 48 % |
| réglages | 54,0 | 57,0 | 52 % |
| doigt | 59,5 | 59,5 | 60 % |
| navigation | 42,8 | 34,0 | 70 % |
| feuille | **34,9** | 56,5 | 34 % |
| ressorts | 59,9 | 60,1 | 43 % |
| calculatrice | **17,4** | 58,8 | 86 % |
| pages verre | **9,1** | 53,5 | 83 % |
| saisie | 18,7 | 46,3 | 24 % (kbd 43 %, premier clavier après le démarrage) |

- **Ce qui va** : les listes, Réglages, les vrais glissés et les ressorts tiennent ~55-60 i/s à l'écran.
- **Ce qui ne va pas, c'est le verre** :
  - les boutons en verre tombent à 17 i/s, et 120 éléments en verre à 9 i/s. Pendant ce temps, backboardd est à 83-86 % d'un cœur, avec 32 000-35 000 appels système par seconde ;
  - la feuille (35 i/s) utilise aussi le verre sous iOS 26.
- **Repos** : 19 i/s à l'écran, ce qui est normal, car presque rien ne change.
- **Navigation** : l'écran (43 i/s) dépasse l'app (34 i/s). Le serveur de rendu anime seul, alors que le fil principal de l'app est lent.
- **Saisie** : `kbd` et MTLCompilerService compilent et chargent au premier usage après le démarrage (caches froids).

Suite : réduire le coût par image du verre dans backboardd, en commençant par `mach_msg2`/IOKit du pilote GPU et les `sysctl`/`write` dans son thread display (voir [ui-perf.md](ui-perf.md)).
