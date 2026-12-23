# iOS 27.2 sur le Galaxy S10 : où on en est

Mis à jour le 23 décembre 2026, 9 h 45. Image sur le téléphone : `boot-hw18`.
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

Tout le travail porte sur **le pilote GPU natif** : le fond d'écran, l'horloge, les widgets et les shaders refusés. Le reste est en pause depuis le 22 décembre, 15 h 25.

| Chantier | État | Ce qu'on a découvert | Ce qui reste |
|---|---|---|---|
| PanVK et choix au démarrage | ⏸️ | Volume bas au démarrage choisit PanVK. Il garde le GPU depuis `boot-hw15`, affiche fond d'écran et icônes, mais il est lent, l'horloge est brouillée et les widgets sont vides | plus de corrections : il sert de modèle pour le pilote natif |
| Plantage du GPU | ⏸️ | une image partagée était effacée pendant que le GPU la lisait ; corrigé dans `boot-hw13` | trouver ce qui remplissait la mémoire du noyau |
| Fond d'écran, widgets | 🔄 | affichés par le pilote natif depuis `boot-hw16`. Le fond d'écran arrive environ 4 minutes après le démarrage ; des petits traits apparaissent parfois dans les images | supprimer le retard et les traits ; aperçus de Maps |
| Horloge de l'écran de verrouillage | 🔄 | bien dessinée au premier affichage, abîmée dès qu'un chiffre change (vu par le propriétaire) | trouver ce qui reste de l'ancien chiffre |
| Fluidité | 🔄 | 50 à 58 images par seconde vues sur quelques mouvements de `boot-hw18` ; restent des blocages. Deux causes : des tâches ratées du GPU (30 dans la capture du 23 au matin) et des shaders manquants | nouveau pilote, puis mesurer contre `boot-hw16` |
| Capture d'écran d'iOS | ⬜ | Power + Volume haut arrivent au noyau, aucune photo trouvée | voir ce qu'iOS en fait |
| Photos | 🟡 | s'ouvre sur `boot-hw16` (vu par le propriétaire), après s'être fermée au premier essai du même démarrage | vérifier qu'elle s'ouvre dès le premier essai après un redémarrage |
| Icônes | 🔄 | dessinées sans GPU, encore 65 % d'un cœur au deuxième démarrage. Sur le GPU, leur programme dépassait sa limite de mémoire. Le shader refusé est corrigé dans le code | essayer avec le nouveau pilote ; voir pourquoi elles sont refaites |
| Décodage vidéo matériel | ⏸️ | pilote de Scion adapté, il compile | le brancher, l'essayer, le relier à iOS |
| Appareil photo | ⏸️ | pilote écrit | premier essai sur le téléphone |
| Shaders | 🔄 | les gros sont dans le stockage permanent ; un fichier de shaders ajoutable par USB est écrit | refaire tous les shaders avec le nouveau compilateur ; finir les refus |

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
| Fond d'écran | 🟡 | affiché 3 min 15 s après le redémarrage au plus tard, sur le stockage permanent |
| Horloge de l'écran de verrouillage | 🟡 | une version simple s'affiche au démarrage, puis disparaît |
| Centre de contrôle | 🟡 | les petits boutons ronds sous luminosité et volume sont vides, sauf à certains démarrages |
| Shaders prêts d'avance | 🟡 | 641 dans `boot-hw10` ; 63 compilations encore relevées dans `boot-hw9` |

### Réseau

| Fonction | État | Détail |
|---|---|---|
| Wi-Fi : trouver et rejoindre un réseau | 🟡 | la fenêtre du mot de passe et la connexion sont rapides depuis `boot-hw13` ; pas de connexion automatique après un redémarrage |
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
| USB : console de diagnostic | 🟡 | se bloquait, correction dans `boot-hw6`, à vérifier |
| USB : fichiers depuis un ordinateur | ⬜ | |
| Carte SD | ⬜ | |

### Applications

| Fonction | État | Détail |
|---|---|---|
| Réglages | 🔄 | se fige à l'ouverture de la page Wi-Fi ; des icônes restent blanches |
| Photos | 🔄 | se ferme dès l'ouverture |
| News | 🟡 | présente, mais cachée hors États-Unis, Royaume-Uni, Australie et Canada (très probable) |
| Safari | ✅ | Google s'affiche |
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
