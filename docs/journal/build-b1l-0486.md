# B1L-0486 et 0487 : écritures, attente de l'écran, triple tampon de CoreAnimation

Date : 2026-12-06. Source : journal du dépôt privé, repris tel quel.

- 0486 (set v178, BOOT 641483b0…) : abandon des écritures (`storeAction DontCare` et memoryless) avec une garde « lot
  partagé », et flip sans attente avec deux tampons (le pilote attendait l'écran à `-commit` via `kern.hakios.zc_busy`).
  Retour du propriétaire : **le jaune est revenu**, **des icônes du Centre de contrôle clignotent** (luminosité),
  **aucun gain de fluidité**. Mesuré : 26–33 images/s, l'attente passée de l'échange au pilote (1–1,8 s par 10 s).
- Analyse de QuartzCore 23G90 (désassemblage) : `tripleBuffered` = latence de présentation non nulle ; réglages
  `CA_FORCE_TRIPLE_BUFFERED_LATENCY`, `CA_LOG_TRIPLE_BUFFERING` présents ; QuartzCore attend aussi des rappels relbuf
  que le noyau n'envoie pas (voir les questions ouvertes du dépôt privé). backboardd tournait avec `CA_DISABLE_ASYNC*` (contournement du rendu
  CPU, B1L-0013).
- 0487 (set v179, BOOT 8c337022…, commit bcd9617, flashé avec l'accord du propriétaire) : abandon des écritures et flip
  sans attente retirés ; `CA_FORCE_TRIPLE_BUFFERED_LATENCY=1` + `CA_LOG_TRIPLE_BUFFERING=1` ; plus de `CA_DISABLE_ASYNC*`
  avec le rendu GPU.
- Mesuré en 0487 (Centre de contrôle, curseur) : **37,8 à 48,9 images/s** (26–33 en 0486, 30–42 en 0485) ; pas de
  jaune sur la capture. CoreAnimation n'a **pas** pris de 3e tampon (toujours 1 surface de balayage) et n'a rien
  journalisé sur le triple tampon dans la capture USB.
- Profil CPU de backboardd en 0487 (symboles du noyau 0487) : échantillons noyau 13 600–17 000 par 10 s contre
  6 700–8 800 en utilisateur. Le noyau tourne surtout dans les files de travail GCD : verrou `workq` disputé
  (`lck_ticket_contended` sous `workq_unpark_continue` / `workq_park_and_unlock`, ~2 800 échantillons), réveils de
  threads, attentes de barrière GPU (`hakios_mali_wait` par `HakiosMaliUserClient::externalMethod`, ~1 500) et
  l'attente de l'écran (`b2l_zc_show`, ~650).
