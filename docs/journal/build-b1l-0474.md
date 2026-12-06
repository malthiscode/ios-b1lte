# G0 : B1L-0474, le GPU rendu à SpringBoard, iconservicesagent et chronod

Date : 2026-12-05. Source : journal du dépôt privé, repris tel quel.

- Image 0474 = 0473 (même noyau iOS 92019fcd…) + `b2l_gpu_icons=1` sur la ligne iOS du loader, iOS par défaut au menu.
  BOOT avant = 0473 (9418fc50…), après = 8e935a44… (BOOT-OK). Accord du propriétaire : « Oui, build et flashe ».
- Résultat :
  - SpringBoard reçoit le device Mali ;
  - le dock est dessiné ;
  - la 3e rangée d'icônes est coupée (seule une bande en bas) ;
  - une icône de la 2e rangée est un carré gris ;
  - les widgets sont des formes noires cassées.
- Plantage : SpringBoard s'arrête par SIGABRT dès que RenderBox demande un sampler à filtre 2 (bicubique) : « precondition
  failure: unable to allocate sampler state: 4 », refusé par le compilateur (« filters 2 and 2 »).
  - Au 1er démarrage : 3 fois en 11 s, puis launchd redémarre le téléphone (« critical process crashes: SpringBoard »).
  - Au 2e démarrage : l'accueil tient, mais l'ouverture du Control Center provoque le même plantage et le même redémarrage.
- Le correctif existe déjà dans `hakiosmetal_air.m` (B1L-0466, filtre > linéaire dessiné en linéaire), fait pour macOS.
  Le pilote iOS installé (set v169) ne l'a pas : aucune ligne `B2L SAMPLER` dans le journal.
- Suite : reconstruire le set Metal iOS (v170) avec ce correctif et l'installer sur SYSTEM, ce qui demande l'accord du
  propriétaire. En attendant, la 0473 permet de revenir à l'état stable.
