# B1L-0384 — Ce que le pilote Metal coûtait pour rien dans backboardd (set v169)

## But
Le recensement 0383 ([build-b1l-0383.md](build-b1l-0383.md)) a montré que le temps noyau de backboardd vient surtout de notre pilote Metal. Le propriétaire a validé les corrections 1 à 3 de [ui-perf.md](ui-perf.md).

## Changement
1. **libhakiosmetal** (`userspace/metal/scion/hakiosmetal_air.m`, sauvegarde `.before-0384`) : `b2l_note_pass` (B1L-0135) ne s'exécute plus à chaque dessin, sauf le compteur `B2L LG`.
   Avant, il faisait à chaque dessin un `snprintf`, des appels Objective-C et jusqu'à 256 `strcmp`. Une fois ses 256 sortes vues, chaque sorte nouvelle donnait un `printf` + `fflush` sur stdout, soit ~2 000 `write` par seconde.
2. **Mesa `pan_jm.c`** (par `userspace/mesa/air-b2l/apply.py`, sauvegarde `.before-0384`) : `b2l_chain_failures` (B1L-0093) relit le tableau des échecs du noyau au plus toutes les 100 ms, et non plus à chaque chaîne envoyée. Le nom de la sysctl n'est résolu qu'une fois (`sysctlnametomib`). Ça supprime ~6 000 `sysctlbyname` par seconde, soit 2 appels système chacun. Un échec GPU est dit avec au plus 100 ms de retard.
3. **Mesa `pan_job.c` / `pan_context.c`** (même `apply.py`) : le tableau `bos` d'un lot (un octet par numéro de tampon, ~16 Ko) est gardé dans l'emplacement du lot et vidé pour le lot suivant. Avant, il était libéré à chaque nettoyage, et libmalloc rendait les pages au noyau à chaque fois (~2 500 `madvise` par seconde). Les tableaux gardés sont libérés avec le contexte.
4. **Set v169** : `b2l-metal-v168` / `B2LMetalv168` deviennent v169 dans `B2LMetalAccel.cpp`, `b2l_exec_graphics_diag.h` et `b2l_userspace_seed.h` (sauvegardes `.before-0384`), sinon l'ancien pilote reste chargé.

## Résultat
BOOT-OK (relu `de6a472d…`), SYSTEM-OK. Le téléphone a été redémarré vers iOS par adb, puis le câble rebranché par le propriétaire. Mesure : `b2l-usb.py uiperf --sc` (`out/logs/uiperf-20261127-202957.txt`).

**Le gaspillage est parti.** Appels système Unix de backboardd sur 10 s :
- calculatrice : 212 658 → 33 200 ;
- pages verre : 193 175 → 30 915 ;
- soit −84 %.

Le fil `com.apple.coreanimation.display` passe de 61-72 % à 44-60 % d'un cœur. Les messages Mach (IOKit SUBMIT et WAIT_BO) restent ~130 000 par 10 s : ils n'étaient pas visés.

**Mais l'écran n'affiche pas plus d'images :**

| Phase | écran 0382 | écran 0384 | GPU occupé | fil display |
|---|---|---|---|---|
| liste | 58,3 | 55,9 | 38-44 % | 29 % |
| réglages | 54,0 | 53,6 | 44-47 % | 31 % |
| doigt | 59,5 | 58,4 | 47 % | 36 % |
| navigation | 42,8 | 46,5 | 48 % | 47 % |
| feuille | 34,9 | 38,3 | 36 % | 24 % |
| ressorts | 59,9 | 59,9 | 41 % | — |
| calculatrice | 17,4 | 17,6 | **57-79 %** | 44 % |
| pages verre | 9,1 | 9,6 | **54-65 %** | 53-60 % |

**Pourquoi : dans le verre, c'est le GPU qui limite.** Les lignes `mali: GPU busy` du noyau le montrent :
- pendant la calculatrice, 17 101 paires de tâches (sommets + fragments) en 5 s, soit **~195 passes de rendu par image affichée** ;
- chaque passe coûte ~38 µs de sommets et ~193 µs de fragments, soit ~45 ms de GPU par image : 20 i/s au mieux. On mesure 17,6 ;
- pendant les pages en verre, c'est ~320 passes par image et ~62 ms de GPU.

Le GPU tourne bien à 650 MHz (`B2L THERMAL … gpu 650000`) : ce n'est pas l'horloge.

**Ce qui reste du côté du noyau : les trous entre les tâches.** `b2l_mali_core.c` envoie une seule tâche à la fois (`mali_worker` → `hakios_mali_submit`). Il attend sa fin en lisant le GPU en boucle (20 × 10 µs, puis des pauses de 50 µs) au lieu de son interruption, puis passe à la suivante. Le GPU attend donc entre deux tâches :
- calculatrice : 21 % du temps, soit ~31 µs par tâche (34 200 tâches en 5 s) ;
- pages verre : ~35 %, soit ~56 µs par tâche.

Dans le même temps, le fil display de backboardd attend 40-55 % du temps dans sa boucle d'événements (`B2L PROF WAIT` : `mach_msg` sous `CFRunLoop`), c'est-à-dire la fin de l'image précédente. Le processeur et le GPU s'attendent en partie l'un l'autre.
