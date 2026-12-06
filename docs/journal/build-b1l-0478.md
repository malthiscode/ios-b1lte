# B1L-0478 : mémoire et vitesse du GPU d'après HakiOS (M0, M1, M2, V1, set v172)

Date : 2026-12-05. Source : journal du dépôt privé, repris tel quel.

- Set v172 installé par le nouveau `scripts/system-add-set.sh` : **92 s** (empreintes par bloc, 6 blocs écrits et
  relus) au lieu d'une dizaine de minutes. BOOT 0478 (e8021642…, BOOT-OK). Accord du propriétaire : « Oui, flashe ».
- Noyau : fermeture différée des tampons (le fil Mali les retire entre deux tâches), tampons ≥ 256 Ko gardés pour le
  même programme, équité (hors backboardd, une tâche en avance, 30 ms au plus), empreinte par client toutes les 60 s.
- Set v172 : pool de textures plafonné à 32 Mo hors backboardd ; constantes poussées en registres (`B2L_PAN_PUSH_ALL`)
  et pas de CRC de tuiles (`PAN_MESA_DEBUG=nocrc`), d'après la version Mali de HakiOS ; nouveau cache de shaders.
- Mesuré (backboardd, par tranche de 10 s, 0477 → 0478) :
  - fermeture (0x09) : ~1 000 ms au total, 1,5 ms en moyenne → **20 ms au total, 30 µs en moyenne** ;
  - création (0x42) : 1,7–2,3 s, 2,7–3 ms en moyenne → 0,6–1 s, 0,8–1,4 ms ; tampons gardés : 17 redonnés pour
    76 créés (beaucoup de tailles différentes, à améliorer) ;
  - équité : 676 envois ont attendu leur tâche précédente, 436 ms en tout (hors backboardd).
- Mémoire (60 s après le démarrage) : iconservicesagent **18 Mo** d'empreinte (5 Mo projetés depuis le noyau),
  aucun processus tué pour sa limite. backboardd : 742 Mo, dont 561 Mo de mémoire propre (CPU) et 168 Mo projetés.
- Accueil : toutes les icônes dessinées, pas de traits visibles sur la capture (style par défaut).
- Étude de la fusion des passes : panfrost fusionne déjà les encodeurs de mêmes cibles ; les 195–320 passes viennent
  des dépendances (lecture d'une cible encore en attente). Prochaine étape : les compter par raison.
