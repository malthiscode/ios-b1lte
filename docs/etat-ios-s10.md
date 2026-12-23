# iOS 27.2 sur le Galaxy S10 : où on en est

Mis à jour le 23 décembre 2026, 21 h 30. Image sur le téléphone : `boot-hw31` (Fichiers corrigé ; USB revenu seul en 30 s sur les cinq derniers flashs).
Prochaine image : `boot-hw32`, avec le nouveau pilote GPU : Photos, couleurs de la Terre, fonds « iOS 27 » ; pilote en cours d'écriture.
Contenu du système : voir [contenu-image-systeme.md](contenu-image-systeme.md).
Port : noyau HakiOS, identité iPhone 11, branche `hakios-s10`.

| Signe | Sens |
|---|---|
| ✅ | marche, vu ou mesuré sur le téléphone |
| 🟡 | marche en partie |
| 🔄 | quelqu'un travaille dessus maintenant |
| ⬜ | pas commencé sur ce port |
| ⏸️ | en pause, découvertes notées |

## En ce moment

Tout le travail porte sur **le pilote GPU natif** (fond d'écran, horloge, widgets, shaders refusés) et sur **ce qui charge le processeur** (noyau, Fichiers). Le reste est en pause depuis le 22 décembre, 15 h 25.

| Chantier | État | Ce qu'on a découvert | Ce qui reste |
|---|---|---|---|
| PanVK et choix au démarrage | ⏸️ | Volume bas au démarrage choisit PanVK. Il garde le GPU depuis `boot-hw15`, affiche fond d'écran et icônes, mais il est lent, l'horloge est brouillée et les widgets sont vides | plus de corrections : il sert de modèle pour le pilote natif |
| Plantage du GPU | ⏸️ | une image partagée était effacée pendant que le GPU la lisait ; corrigé dans `boot-hw13` | trouver ce qui remplissait la mémoire du noyau |
| Fond d'écran, widgets | 🔄 | affichés ; un rectangle autour d'un widget ne montre parfois que le fond d'écran, le temps d'un flash, aussi dans la page Aujourd'hui ; le widget Notes a flashé sur `boot-hw21` ; cause inconnue | trouver la passe en cause ; aperçus de Maps |
| Horloge de l'écran de verrouillage | ✅ | bien dessinée depuis `boot-hw24` (vu par le propriétaire) : le noyau annonçait en 8 bits par couleur une image qui en a 10 | rien |
| Fluidité | 🔄 | même parcours : 39 % d'images en retard sur `boot-hw16`, 17 % sur `boot-hw18` ; aucune tâche ratée du GPU dans les 90 premières secondes de `boot-hw21` ; `boot-hw21` monte le GPU à sa vitesse maximale permise quand l'interface bouge (effet pas encore mesuré) ; le noyau prenait environ 70 % d'un cœur en permanence : en partie les pilotes du tactile et du stockage qui tournent à vide, le reste inconnu | mesurer `boot-hw21` ; essayer `boot-hw22` (ces deux pilotes dorment au lieu de tourner) ; Control Center lent après une attente |
| Capture d'écran d'iOS | ⬜ | Power + Volume haut arrivent au noyau, mais la capture ne se déclenche pas, aucune photo trouvée | voir ce qu'iOS en fait |
| Photos | 🔄 | plante à l'ouverture depuis qu'elle contient une image : shader refusé (images choisies dans une liste) | correction en cours, pour `boot-hw32` |
| Icônes | ✅ | toutes dessinées par le GPU et correctes sur `boot-hw28`, stock refait à neuf (captures de l'accueil et de Réglages) | refaire le stock tout seul quand le pilote change |
| Décodage vidéo matériel | ⏸️ | pilote de Scion adapté, il compile | le brancher, l'essayer, le relier à iOS |
| Appareil photo | ⏸️ | pilote écrit | premier essai sur le téléphone |
| Shaders | 🔄 | paquet frais de 1037 entrées dans `boot-hw21`, lu par le pilote ; dégradés refusés corrigés : compilation vérifiée sur le Mac, image pas encore confirmée sur le téléphone ; nombre encore préparés sur le téléphone pas remesuré | confirmer l'image des dégradés ; remesurer les compilations |
| Fichiers et téléchargements | 🟡 | « Parcourir » et « Sur mon iPhone » s'ouvrent sur `boot-hw31` : le noyau ne donnait pas la liste des attributs du disque système | essayer un téléchargement de Safari, puis le retrouver après un redémarrage |

**Dernières réussites :** le GPU agrandit l'image (1,5 ms par image, contre environ 20 ms de processeur avant), l'horloge interne
corrigée, et l'écran de réglage de la lampe ne fait plus planter l'interface.

## La fiche du téléphone

### Démarrage et système

| Fonction | État | Détail |
|---|---|---|
| Démarrer iOS jusqu'à l'écran d'accueil | ✅ | |
| Processeur | 🟡 | 6 cœurs sur 8 : les 4 rapides et 2 des 4 économes ; la fréquence des 2 plus rapides est gérée depuis `boot-hw7`, gain pas mesuré |
| Fréquences et limite de chaleur | ✅ | le processeur ralentit à partir de 83 °C |
| Horloge interne | ✅ | iOS la lit à 24 MHz depuis `boot-hw9` ; avant, des attentes ne duraient rien |
| Garder ses données après un redémarrage | ✅ | stockage permanent de 64 Go depuis `boot-hw18` : un fichier témoin et les shaders retrouvés après redémarrage |
| Vraie veille écran éteint | ⬜ | |
| Batterie : niveau affiché | ✅ | la température n'est pas lue |
| Heure juste sans internet | ✅ | lue sur l'horloge du téléphone |
| Code de verrouillage | ⬜ | |

### Écran et graphismes

| Fonction | État | Détail |
|---|---|---|
| Affichage | ✅ | dessiné en 828 x 1792, agrandi par le GPU en 1,5 ms par image |
| Tactile multipoint | ✅ | |
| Luminosité | ✅ | le curseur marche |
| Luminosité automatique | ⬜ | demande le capteur de lumière |
| Interface dessinée par le GPU | 🟡 | animations plus fluides depuis `boot-hw9` ; saccades quand un shader se compile, éléments parfois absents |
| Déverrouillage | 🟡 | un peu mieux depuis `boot-hw4`, pas mesuré |
| Fond d'écran | 🟡 | affiché ; la galerie s'ouvre sans planter depuis `boot-hw27` ; la Terre est entière sur `boot-hw28`, mais ses couleurs sont fausses, et sa vignette est une vieille image ; les fonds « iOS 27 » sont noirs ; galerie à 30 images par seconde environ, 20 avec la Terre ouverte |
| Horloge de l'écran de verrouillage | ✅ | bien dessinée depuis `boot-hw24` (vu par le propriétaire) |
| Centre de contrôle | 🟡 | tous les boutons et le verre présents sur une capture de `boot-hw19` ; l'ouverture peut rester lente après une attente |
| Shaders prêts d'avance | 🟡 | 1267 dans `boot-hw28` (807 dans `boot-hw26`) ; le service des icônes en compile encore quelques-uns |

### Réseau

| Fonction | État | Détail |
|---|---|---|
| Wi-Fi : trouver et rejoindre un réseau | ✅ | se reconnecte tout seul au démarrage depuis `boot-hw27` : adresse reçue en 18 s, une fois sur une |
| Wi-Fi : internet | ✅ | 24 Mo reçus et l'heure réglée par le réseau, d'après le journal |
| Wi-Fi : tenue et débit | 🟡 | des paquets perdus à l'envoi pendant un gros téléchargement |
| Wi-Fi : réseaux WPA3 seulement | ⬜ | refusés |
| Bluetooth : trouver et connecter un appareil | ✅ | l'appairage est oublié à chaque redémarrage |
| Bluetooth : son dans les écouteurs | ✅ | entendu dans les écouteurs le 22 décembre |
| Données mobiles | ⬜ | réaliste, compter plusieurs semaines |
| SMS | ⬜ | probable après les données |
| Appels | ⬜ | incertain |
| GPS | ⬜ | difficile, dépend d'un programme fermé de Broadcom |
| NFC | ⬜ | |

### Son et vibrations

| Fonction | État | Détail |
|---|---|---|
| Haut-parleur | ✅ | sons du système |
| Clic du clavier | ⬜ | muet, cause inconnue |
| Micro | ✅ | la courbe suit la voix |
| Enregistrer dans Dictaphone | ✅ | enregistre et relit ; perdu au redémarrage |
| Vibrations | ✅ | |

### Photo et vidéo

| Fonction | État | Détail |
|---|---|---|
| Caméra arrière | 🔄 | pilote écrit, jamais essayé sur ce port |
| Autres caméras | ⬜ | téléobjectif et grand-angle répondaient sur l'ancien noyau |
| Lampe torche | 🟡 | allumer, éteindre et régler l'intensité marchent ; le panneau est lent et incomplet au début |
| Décodage vidéo matériel | ⬜ | les vidéos sont décodées par le processeur ; faisable d'après un pilote qui marche sur le Galaxy S9 |

### Boutons, capteurs et prises

| Fonction | État | Détail |
|---|---|---|
| Volume haut et bas | ✅ | |
| Bouton marche | ✅ | éteint et rallume l'écran, réveil lent |
| Bouton Bixby en bouton d'accueil | 🟡 | ajouté, pas confirmé |
| Rotation de l'écran | ⬜ | demande l'accéléromètre |
| Capteur de proximité | ⬜ | |
| Empreinte digitale | ⬜ | |
| USB : console de diagnostic | 🟡 | revient seule après 30 s à chaque flash depuis `boot-hw27` ; s'est tue deux fois sur `boot-hw26` et `boot-hw27`, cause inconnue |
| USB : fichiers depuis un ordinateur | ⬜ | |
| Carte SD | ⬜ | |

### Applications

| Fonction | État | Détail |
|---|---|---|
| Réglages | 🟡 | icônes correctes depuis `boot-hw28` ; la page Wi-Fi se figeait, pas revérifiée |
| Fichiers | 🟡 | s'ouvre, « Sur mon iPhone » présent et vide ; enregistrement pas encore essayé |
| Installer une app (`.ipa`) | ✅ | depuis le Mac, par USB, avec l'installateur d'iOS ; app d'essai installée et ouverte sur `boot-hw27` ; pas les apps de l'App Store, chiffrées |
| Traits sur les emojis et le chronomètre | ✅ | disparus depuis `boot-hw23` (vu par le propriétaire) |
| Photos | 🔄 | se ferme dès l'ouverture |
| News | 🟡 | présente, mais cachée hors États-Unis, Royaume-Uni, Australie et Canada (très probable) |
| Safari | 🟡 | Google s'affiche ; un téléchargement va à 100 % mais le fichier n'est pas enregistré |
| Safari : petits dessins d'une page | 🔄 | loupe et micro de Google parfois traversés de fines lignes horizontales ; nouveau, cause inconnue, on ne sait pas si le GPU ou le processeur les dessine |
| Safari dessiné par le GPU | ✅ | vu dans le journal du 22 décembre |
| Météo, Bourse | 🟡 | s'ouvrent, contenu pas vérifié |
| App Store et compte Apple | ⬜ | pas essayés sur ce port |

## La suite, dans l'ordre

1. **Internet utilisable :** Safari ouvre des pages, le Wi-Fi tient plusieurs minutes sans coupure.
2. **Écran rapide et fiable :** mémoire du GPU d'abord, puis horloge et fond d'écran au démarrage.
3. **Shaders :** remplir le cache de l'image, puis le garder d'un démarrage à l'autre.
4. **Son complet :** Dictaphone, écouteurs Bluetooth, clavier.
5. **Appareil photo et lampe torche.**
6. **Données gardées sur le téléphone.** Beaucoup d'autres points en dépendent.
7. **Batterie, rotation, veille.**
8. **Décodage vidéo matériel.**
9. **Modem.** Le plus gros et le moins documenté.

Une ligne passe à ✅ seulement quand c'est vu ou mesuré sur le téléphone. Les notes techniques sont dans
`feuille-de-route.md` et dans `Documentation/` du dépôt HakiOS.
