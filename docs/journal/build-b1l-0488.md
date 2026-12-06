# B1L-0488 — attente de l'écran dans SwapWait, barrières sur un thread fixe

Date : 2026-12-06. Source : journal du dépôt privé, repris tel quel.

- **Changements :**
  - noyau : un échange d'image rend la main, et le `SwapWait` suivant (appelé par QuartzCore dans `can_update_`) attend l'écran ;
  - pilote Metal : les barrières GPU sont attendues sur un thread fixe `b2l.metal.fences`, et non plus sur une file GCD ;
  - set v180 ; BOOT `1aabdf40…`.
- **Analyse 0487 qui a guidé le build :**
  - attente de l'écran : 4,8 s sur 10 s ;
  - verrou Mesa : 1 ms d'attente sur 5 s ;
  - rejeu du `-commit` : ~6 % du temps ;
  - l'interruption GPU reste éteinte, d'après les mesures de 0385.
- **Mesure (Centre de contrôle, curseur de luminosité) :**
  - le mode marche : 416 échanges sur 416 laissés à `SwapWait`, aucun retour à l'ancien mode ;
  - mais CA appelle `SwapWait` presque aussitôt : ~6 à 9,5 ms d'attente par image, l'attente a seulement changé de place ;
  - 39 à 41,6 i/s, contre 37,8 à 48,9 en 0487 : pas de gain mesuré.
- **Nouveau :** dans une fenêtre de 10 s, le noyau a vu 3 surfaces scan-out et a basculé en mode async (0483).
  - Les échanges n'ont pourtant touché que 2 adresses, et le pilote a fait 4234 lectures « occupé ».
  - Risque de clignotement, à confirmer à l'œil.
  - Verrou Mesa : 1067 ms d'attente sur 5 s dans cette fenêtre.
- **Capture :** pas de jaune, et la même image qu'en 0487.
