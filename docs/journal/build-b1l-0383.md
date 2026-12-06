# B1L-0383 — Recensement des appels de backboardd (set v168)

## But
L'étape suivante du plan UI perf ([ui-perf.md](ui-perf.md)) : savoir **qui** appelle le noyau dans backboardd, et quoi exactement. Le profileur B2L PROF ne donne que l'appelant immédiat.

## Changement
- **Noyau** : `b2l_diag.c` reçoit un recensement, éteint par défaut. Avec la sysctl `kern.redwood.b2l_sc` : 1 le remet à zéro et le démarre, 0 l'arrête et imprime `B2L SC` / `B2L SC TOP`.
  - Il passe par les crochets B2L déjà présents : `b2l_diag_wait("syscall")` avant chaque appel système Unix, et `b2l_diag_ipc` à chaque message Mach envoyé.
  - Il compte seulement pour backboardd (`b2l_prof_task`), par numéro, par fil (display ou autre) et par 5 adresses de retour (`backtrace_user`).
  - Il ajoute la MIB pour `sysctl`, le fd et la taille pour `write`, et les pages et le conseil pour `madvise`.
  - Sauvegarde : `.before-0383`.
- **B2L Diag** : `b2ldiag://uiperf?sc` allume le recensement au début de chaque phase et l'arrête à la fin. Côté Mac : `b2l-usb.py uiperf --sc`.

## Résultat
BOOT-OK (relu `8a152062…`), SYSTEM-OK, aucun nouvel avertissement. Le recensement coûte peu : la calculatrice affiche 17,1 i/s à l'écran, contre 17,4 sans lui.

Pendant la calculatrice (10 s), backboardd fait **212 700 appels système et envoie 129 000 messages Mach**. Presque tout vient de notre pilote Metal. Pour retrouver les bibliothèques, j'ai cherché les adresses de retour dans les binaires du set v168, avec un glissement multiple de 16 Ko. Elles tombent dans :
- `libhakiosair.dylib`, glissée de 0x117400000 ;
- `libhakiosmetal.dylib`, glissée de 0x114600000.

| Quoi | Nombre / 10 s | D'où (symboles des bibliothèques) |
|---|---|---|
| `IOConnectCallMethod` (msg 2865) depuis le fil display | ~125 000 | `panfrost_draw_vbo → panfrost_batch_submit → jm_submit_batch_v7 → jm_submit_jc → drmIoctl`. Moitié **SUBMIT** (0x40, 55 000 × 32 µs = 1,8 s), moitié **WAIT_BO** (0x41, 58 800 × 18 µs = 1,1 s, des coups d'œil de Mesa sur les tampons) |
| `sysctl` depuis le fil display | ~58 000 | `jm_submit_jc → b2l_chain_failures` (B1L-0093). À **chaque** envoi, `sysctlbyname("kern.hakios.mali_failures")` relit tout le tableau des échecs (recherche du nom + lecture) |
| `write` sur stdout (fd 1), 100 à 124 octets | ~20 000 | `libhakiosmetal`, `b2l_note_pass` (B1L-0135), appelé dans `runDraw`. Son tableau de 256 combinaisons est plein, donc chaque combinaison nouvelle est écrite (`printf` + `fflush`). Avant cela, chaque dessin fait un `snprintf` avec des appels Objective-C et jusqu'à 256 `strcmp` |
| `madvise(FREE_REUSABLE)` de 16 Ko | ~25 000 | malloc ← `panfrost_batch_cleanup` / `panfrost_batch_submit` : des tableaux alloués puis libérés à chaque lot |
| verrous `psynch`, `workq_kernreturn` | ~5 000 | les fils de libdispatch et `b2l_mesa_lock_timed` |

Autres chiffres :
- `B2L LG` compte **50 800 dessins en 10 s**, dont 3 353 en verre et 13 847 flous, pour ~17 images affichées par seconde. Ça fait ~3 000 dessins et ~160 lots GPU par image affichée.
- Une première hypothèse (des dessins refusés, « the draw failed ») est écartée. Après relance de backboardd, ses 3 000 premières lignes vont au journal noyau, et aucune n'est un refus.

Suite : [ui-perf.md](ui-perf.md), « Corrections proposées ».
