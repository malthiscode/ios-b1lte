# iOS 27.2 sur le Galaxy S10 : où on en est

Mis à jour le 22 décembre 2026, 14 h 45. Image sur le téléphone : `boot-hw10`.
Port : noyau HakiOS, identité iPhone 11, branche `hakios-s10`.

| Signe | Sens |
|---|---|
| ✅ | marche, vu ou mesuré sur le téléphone |
| 🟡 | marche en partie |
| 🔄 | quelqu'un travaille dessus maintenant |
| ⬜ | pas commencé sur ce port |

## En ce moment

| Chantier | But | État |
|---|---|---|
| Mémoire du GPU | ne plus refuser de mémoire aux dessins : éléments manquants, sans doute le fond d'écran | 🔄 priorité GPU |
| Garder les données après un redémarrage | réglages, Wi-Fi, appairages, photos, icônes et shaders conservés | 🔄 test d'écriture dans `boot-hw10` |
| Safari et Wi-Fi | ouvrir des pages, tester vraiment le Wi-Fi | 🔄 correction de Safari installée, à tester |
| Écran de verrouillage | horloge visible, fond d'écran dès le démarrage | 🔄 toujours absents dans `boot-hw9` |
| Shaders | ne plus rien compiler pendant l'usage | 🔄 les générer sur le Mac plutôt que les récolter sur le téléphone |
| Dictaphone | des enregistrements qui se relisent | 🔄 le son arrive à iOS, le fichier est vide |
| Appareil photo | reprendre celui de l'ancien noyau | pilote écrit, premier essai à faire |
| Vidéo matérielle, modem, capteurs, batterie | savoir ce qui est faisable, et comment | recherche finie, rien d'écrit encore |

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
| Garder ses données après un redémarrage | 🔄 | réglages, photos, icônes et shaders sont encore en mémoire vive, donc perdus |
| Vraie veille écran éteint | ⬜ | |
| Batterie : niveau affiché | ⬜ | un des prochains chantiers rapides, en lecture seule |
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
| Fond d'écran | 🟡 | apparaît plusieurs minutes après le démarrage |
| Horloge de l'écran de verrouillage | 🟡 | une version simple s'affiche au démarrage, puis disparaît |
| Centre de contrôle | 🟡 | les petits boutons ronds sous luminosité et volume sont vides, sauf à certains démarrages |
| Shaders prêts d'avance | 🟡 | 641 dans `boot-hw10` ; 63 compilations encore relevées dans `boot-hw9` |

### Réseau

| Fonction | État | Détail |
|---|---|---|
| Wi-Fi : trouver et rejoindre un réseau | 🟡 | marche (ouverts et WPA2), mais peine encore à se connecter |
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
| Enregistrer dans Dictaphone | 🟡 | le fichier est vide à la relecture |
| Vibrations | ✅ | |

### Photo et vidéo

| Fonction | État | Détail |
|---|---|---|
| Caméra arrière | 🔄 | pilote écrit, jamais essayé sur ce port |
| Autres caméras | ⬜ | téléobjectif et grand-angle répondaient sur l'ancien noyau |
| Lampe torche | 🟡 | allumer, éteindre et régler l'intensité marchent ; le panneau est lent et incomplet au début |
| Décodage vidéo matériel | ⬜ | faisable d'après un pilote qui marche sur le Galaxy S9 |

### Boutons, capteurs et prises

| Fonction | État | Détail |
|---|---|---|
| Volume haut et bas | ✅ | |
| Bouton marche | ✅ | éteint et rallume l'écran, réveil lent |
| Bouton Bixby en bouton d'accueil | 🟡 | ajouté, pas confirmé |
| Rotation de l'écran | ⬜ | demande l'accéléromètre |
| Capteur de proximité | ⬜ | |
| Empreinte digitale | ⬜ | |
| USB : console de diagnostic | 🟡 | se bloquait, correction dans `boot-hw6`, à vérifier |
| USB : fichiers depuis un ordinateur | ⬜ | |
| Carte SD | ⬜ | |

### Applications

| Fonction | État | Détail |
|---|---|---|
| Réglages | 🔄 | se figeait ; l'horloge corrigée devrait l'arranger, à confirmer |
| Safari | 🔄 | correction installée depuis `boot-hw7`, à tester |
| Safari dessiné par le GPU | ⬜ | après la correction du plantage |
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
