# B1L-0385 — Les trous du GPU mesurés, et la fin de tâche par interruption (noyau, set v169)

## But
En 0384 ([build-b1l-0384.md](build-b1l-0384.md)), le GPU attendait entre deux tâches 21 % du temps pendant la calculatrice et ~35 % pendant les pages en verre. Le propriétaire a demandé les deux suites : mesurer ces trous, et attendre la fin d'une tâche sur l'interruption du GPU.

## Changement (noyau seul ; bibliothèques v169 inchangées)
1. **Mesure** (`bsd/dev/b2l_mali_core.c`, sauvegarde `.before-0385`) : toutes les 5 s, une ligne s'ajoute à `mali: GPU busy` :
   `mali: GPU idle: no job queued X ms, the worker waking Y ms, between queued jobs Z ms; ends seen polling A, after sleeping B; interrupts C (mali_irq N)`.
   - **no job queued** : le GPU n'avait rien à faire, backboardd n'avait encore rien envoyé.
   - **the worker waking** : une tâche est arrivée dans une file vide, et le fil « the Mali's jobs » a mis ce temps à se réveiller.
   - **between queued jobs** : la tâche suivante attendait déjà ; c'est le coût du noyau lui-même.
   - **ends seen polling / after sleeping** : combien de fins de tâche ont été vues pendant les 200 µs de lecture en boucle, et combien après un sommeil (pauses de 50 µs, ou interruption).
2. **Fin de tâche par interruption**, réglable sans redémarrer par `kern.hakios.mali_irq` (0 au démarrage, donc rien ne change au boot) :
   - `0` : comme avant, lecture en boucle 200 µs puis pauses de 50 µs ;
   - `1` : les mêmes 200 µs, puis sommeil jusqu'à l'interruption ;
   - `2` : sommeil sur l'interruption tout de suite, sans boucle, ce qui libère un cœur.

   Chaque sommeil a un plafond de 2 ms : une interruption perdue coûte 2 ms, pas la tâche.
   - **L'interruption** : d'après le DTS du S10 (`mali@18500000`, « JOB » = SPI 0x120), c'est l'INTID GIC **320**. Le commentaire du pilote (SPI 282) venait du 9810 du S9+, pas de ce SoC.
   - **Le GIC** : `pexpert/arm/pe_fiq.c` gagne `b2l_gic_spi(intid, on)`, qui fait Group 1, priorité 0xa0, cible CPU 0 et active la ligne. Le déclencheur (ICFGR) est laissé tel que le boot l'a mis. La ligne n'est active que tant que `mali_irq` vaut 1 ou 2.
   - **Le traitement** : `osfmk/arm64/sleh.c` appelle `b2l_mali_job_irq()` pour l'INTID 320. Celle-ci masque `JOB_INT_MASK` (la ligne reste haute tant que les bits ne sont pas effacés) puis réveille l'attente. Sauvegardes : `.before-0385`.
   - **Le masque** : `JOB_INT_MASK` n'est ouvert que pour la tâche en cours, et remis à 0 à sa fin.
3. **Ce qui n'est pas fait** : « préparer la tâche suivante dans `JS_HEAD_NEXT` » ne sert pas ici. Les tâches alternent les slots (sommets sur JS1, puis fragments sur JS0), et chaque passe dépend de la précédente (tas du tiler commun). Il n'y a donc jamais deux tâches consécutives sur le même slot à enchaîner.

## Mesurer
```
python3 -I ~/Developer/s10-port/b1l-tools/b2l-usb.py uiperf --sc                       # mali_irq 0 (comme 0384)
python3 -I ~/Developer/s10-port/b1l-tools/b2l-usb.py sysctl kern.hakios.mali_irq=2
python3 -I ~/Developer/s10-port/b1l-tools/b2l-usb.py uiperf --sc
```

## Résultat
BOOT-OK (relu `3969c665…`), SYSTEM-OK. Le téléphone a été redémarré vers iOS par adb, puis le câble rebranché par le propriétaire. Trois `uiperf --sc` dans le même démarrage :
- `out/logs/uiperf-20261127-205626.txt` (mali_irq 0) ;
- `-205820.txt` (mali_irq 2) ;
- `-210002.txt` (mali_irq 1).

| Phase (écran, i/s) | irq 0 (comme avant) | irq 2 (interruption seule) | irq 1 (boucle puis interruption) |
|---|---|---|---|
| liste | 56,7 | 59,4 | 59,4 |
| réglages | 55,6 | 56,6 | 56,6 |
| doigt | 58,6 | 59,6 | 53,4 |
| navigation | 46,3 | 44,7 | 46,1 |
| feuille | 38,4 | 38,7 | 35,7 |
| ressorts | 59,9 | 59,9 | 60,0 |
| calculatrice | 17,5 | **14,2** | 18,4 |
| pages verre | 9,7 | **7,8** | 9,8 |
| saisie | 20,2 | 23,8 | 24,5 |

**1. Les trous du GPU viennent de backboardd, pas du noyau.** Pendant la calculatrice (mali_irq 0), sur 5 s :
- « no job queued » : 924 à 1 348 ms. Le GPU n'avait rien à faire : backboardd n'avait encore rien envoyé ;
- « the worker waking » : 11 ms ;
- « between queued jobs » : 100 à 137 ms, soit ~4 µs par tâche ;
- 93 % des fins de tâche sont vues pendant les 200 µs de boucle.

Le chemin noyau du GPU n'est donc pas ce qui retient l'image.

**2. L'interruption marche, mais elle est plus lente que la boucle.**
- Mode 2 : 26 230 interruptions pour 26 231 sommeils, aucune perdue, aucune panique. Mais une tâche de sommets passe de 38 à ~85 µs et un fragment de 190 à ~230 µs : le trajet interruption → CPU 0 → réveil du fil coûte ~45 µs. Le verre recule (14,2 et 7,8 i/s).
- Mode 1 : il garde la boucle pour les tâches courtes et fait comme le mode 0, à la mesure près (18,4 et 9,8 i/s).

`mali_irq` est remis à 0. C'est aussi la valeur à chaque démarrage. Le code reste, éteint : il servira si un jour le cœur de la boucle manque.

**3. Conclusion.** Dans le verre, le GPU est occupé 70-80 % du temps, et le reste du temps il attend que backboardd lui envoie la passe suivante. Les deux sont presque au bout. Le seul levier qui reste est de **faire moins de passes par image** (~195 pour la calculatrice). C'est la piste 3 de [ui-perf.md](ui-perf.md), dans libhakiosmetal et Mesa.
