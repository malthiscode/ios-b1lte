# iOS 27.2 sur le Galaxy S10 : où on en est

Mis à jour le 26 décembre 2026. État vu sur `boot-hw48` ; `boot-hw49` corrige les proportions de la caméra, pas encore confirmé.
Port : noyau HakiOS, identité iPhone 11, branche `hakios-s10`. Contenu du système : [contenu-image-systeme.md](contenu-image-systeme.md).

| Signe | Sens |
|---|---|
| ✅ | marche, vu ou mesuré sur le téléphone |
| 🟡 | marche en partie, ou pas encore vérifié |
| ⬜ | absent ou jamais essayé |

## La fiche du téléphone

### Démarrage et système

| Fonction | État | Détail |
|---|---|---|
| Démarrer iOS jusqu'à l'écran d'accueil | ✅ | |
| Garder ses données après un redémarrage | ✅ | 64 Go, depuis `boot-hw18` |
| Processeur | 🟡 | 6 cœurs sur 8, choix du propriétaire |
| Limite de chaleur | ✅ | le processeur ralentit à partir de 83 °C |
| Widgets et noms des apps au démarrage | 🟡 | widgets plus rapides sans le widget Bourse ; les noms arrivent encore un par un |
| Batterie : niveau affiché | ✅ | la température n'est pas lue |
| Heure juste sans internet | ✅ | |
| Vraie veille écran éteint | ⬜ | |
| Code de verrouillage | ⬜ | |

### Écran et graphismes

| Fonction | État | Détail |
|---|---|---|
| Affichage | ✅ | dessiné en 1242 x 2688 depuis `boot-hw40`, agrandi par le GPU sur la dalle de 1440 x 3040 |
| Tactile multipoint | ✅ | |
| Luminosité : curseur | ✅ | |
| Luminosité automatique | ✅ | mesurée sur `boot-hw44` : l'écran monte et baisse avec la lumière de la pièce ; réglage dans Accessibilité ; plein soleil pas mesuré |
| Interface dessinée par le GPU | 🟡 | liste à 59 images par seconde, centre de contrôle vers 48, écran plein de verre vers 30 ; flashs possibles quand il y a beaucoup de verre |
| Icônes, horloge, fonds d'écran | ✅ | planètes et fonds « iOS 27 » compris |
| Jeux 3D (Metal) | 🟡 | S10 Arcade restait noir sur `boot-hw48` : le pilote refuse le lissage 4x des images à couleurs étendues |
| Rotation de l'écran | ⬜ | demande l'accéléromètre |

### Réseau

| Fonction | État | Détail |
|---|---|---|
| Wi-Fi | ✅ | se reconnecte seul ; pertes à l'envoi pendant un gros téléchargement ; réseaux WPA3 seulement refusés |
| Bluetooth : appareils et son | ✅ | l'appairage était oublié à chaque redémarrage, pas revérifié |
| Données mobiles, SMS, appels | ⬜ | pas commencé ; plusieurs semaines, appels incertains |
| GPS | ⬜ | dépend d'un programme fermé de Broadcom |
| NFC | ⬜ | |

### Son et vibrations

| Fonction | État | Détail |
|---|---|---|
| Haut-parleur | ✅ | |
| Micro et Dictaphone | ✅ | |
| Vibrations | ✅ | |
| Clic du clavier | ⬜ | muet, cause inconnue |

### Photo et vidéo

| Fonction | État | Détail |
|---|---|---|
| Caméra arrière : aperçu et photo | 🟡 | 30 images par seconde sur `boot-hw47` ; proportions fausses jusqu'à `boot-hw48` ; couleurs encore étranges |
| Zoom 1x et 2x | ✅ | vu sur `boot-hw48` ; zoom fait par calcul, pas par le téléobjectif |
| Filmer | 🟡 | le micro donne tout le son demandé ; le son de la vidéo enregistrée n'est pas vérifié |
| Puce de traitement photo (ISP) | ⬜ | étudiée, pas commencée : c'est le processeur qui fait l'image |
| Caméra avant, grand-angle, téléobjectif | ⬜ | |
| Lampe torche | 🟡 | marche ; le panneau est lent et incomplet au début |
| Décodage vidéo matériel | ✅ | vidéo dans Safari jugée parfaite sur `boot-hw44` ; H.264 seulement |
| Encodage vidéo matériel | 🟡 | pilote H.264 branché dans l'image, pas vérifié sur une vidéo filmée |

### Boutons, capteurs et prises

| Fonction | État | Détail |
|---|---|---|
| Boutons volume et marche | ✅ | |
| Bouton Bixby en bouton d'accueil | 🟡 | ajouté, pas confirmé |
| Capteur de lumière | ✅ | |
| Accéléromètre, gyroscope, boussole | ⬜ | derrière la même puce que le capteur de lumière, qui répond |
| Capteur de proximité | ⬜ | |
| Empreinte digitale | ⬜ | |
| Capture d'écran par les boutons | ⬜ | les boutons arrivent au noyau, iOS ne déclenche rien |
| USB : console et envoi de fichiers depuis le Mac | ✅ | |
| USB : fichiers vus par un ordinateur | ⬜ | |
| Carte SD | ⬜ | |

### Applications

| Fonction | État | Détail |
|---|---|---|
| Réglages, Fichiers, Photos | ✅ | |
| Safari | 🟡 | moteur JavaScript accéléré depuis `boot-hw47` ; les blocs manquants pendant le défilement ne sont pas revérifiés |
| Plans | 🟡 | s'ouvre ; vignettes cassées encore sur `boot-hw36` |
| Installer une app (`.ipa`) | ✅ | par USB, signée par l'outil ; pas les apps chiffrées de l'App Store |
| Météo | 🟡 | s'ouvre, contenu pas vérifié |
| App Store et compte Apple | ⬜ | demande de vraies réponses d'Apple pour ce téléphone |

## La suite, dans l'ordre

1. **Pilote GPU :** lissage des images à couleurs étendues, puis le verre à 60 images par seconde.
2. **Caméra :** proportions, puis images brutes prises directement par la puce, couleurs, image faite par le GPU ; l'ISP après.
3. **Capteurs :** accéléromètre et gyroscope, pour la rotation ; ils passent par la puce déjà pilotée pour la lumière.
4. **Autres caméras :** avant d'abord.
5. **Vraie veille,** pour la batterie.
6. **Modem.** Le plus gros et le moins documenté.

Une ligne passe à ✅ seulement quand c'est vu ou mesuré sur le téléphone. Les notes techniques sont dans
`feuille-de-route.md` et dans `Documentation/` du dépôt HakiOS.
