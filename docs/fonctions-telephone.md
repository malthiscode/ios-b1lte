# Galaxy S10 sous iOS 27 : ce qui marche, ce qui manque

26 décembre 2026, d'après `boot-hw49`. « Marche » veut dire vu ou mesuré sur le téléphone.

## ✅ Marche

- **Base :** démarrage, tactile, luminosité à la main et automatique, vibrations, boutons, niveau de batterie, heure.
- **Données :** tout reste après un redémarrage. Installation d'apps `.ipa` par USB.
- **Internet :** Wi-Fi, Safari, téléchargements, vidéo décodée par la puce (H.264).
- **Son :** haut-parleur du bas, micro, Dictaphone, écouteurs Bluetooth.
- **Images :** fonds d'écran, icônes, horloge, widgets, Photos, Fichiers, Réglages.
- **Caméra arrière :** aperçu aux bonnes proportions, zoom 1x et 2x, photo.

## 🟡 Marche à moitié

| Fonction | Ce qui ne va pas | Ce qu'on fait |
|---|---|---|
| Filmer | fait planter la caméra | cause trouvée et corrigée, à essayer |
| Photo prise | pas le même format que l'aperçu ; couleurs étranges | après la vidéo |
| Fluidité, jeux 3D | trop lent dans les scènes lourdes ; textures au loin qui font des vagues ; bords non lissés | en cours |
| Stéréo | le haut-parleur du haut est muet | écrit, à essayer |
| Noms des apps au démarrage | arrivent un par un | plus tard |
| Lampe torche | panneau lent au début | plus tard |
| Plans | vignettes cassées sur `boot-hw36`, pas revérifié | à revérifier |
| Météo | s'ouvre, contenu pas vérifié | à vérifier |
| Processeur | 6 cœurs sur 8 | choix gardé |

## ⬜ Ne marche pas encore

| Fonction | Possible ? | Effort |
|---|---|---|
| Rotation automatique, accéléromètre, gyroscope | oui : la puce des capteurs répond déjà | en cours, environ une semaine au plus |
| Écran éteint contre l'oreille (proximité) | oui, même puce | après la rotation |
| Puce photo (ISP) | incertain : dépend d'une bibliothèque fermée de Samsung | 4 à 8 semaines ; d'autres gains avant |
| Caméra avant | oui | plusieurs jours |
| Grand-angle, téléobjectif | probable | après la caméra avant |
| Vraie veille (batterie) | oui, par étapes | environ une semaine |
| Carte SD | oui | 3 à 5 jours |
| Données mobiles (4G) | oui, un S20 le fait | 4 à 8 semaines |
| SMS | probable | 1 à 3 semaines après la 4G |
| Appels | incertain, dépend de l'opérateur | des mois, peut échouer |
| Partage de connexion | inutile sans 4G : rien à partager | après la 4G |
| AirDrop | incertain : la puce Wi-Fi ne parle pas le protocole d'Apple | à étudier plus tard |
| GPS | incertain, programme fermé de Broadcom | 10 jours ou plus |
| Empreinte digitale | très improbable : iOS exige la puce de sécurité d'Apple | déconseillé |
| Code de verrouillage | pas essayé | inconnu |
| NFC | peu réaliste : iOS attend une autre puce ; Apple Pay exclu | déconseillé |
| App Store, compte Apple | non : il faudrait imiter les certificats d'Apple | exclu |
| Capture d'écran par les boutons, clic du clavier | oui | petits défauts à chercher |

**Appels d'urgence :** ne jamais compter sur ce téléphone.

Le détail technique est dans [etat-ios-s10.md](etat-ios-s10.md).
