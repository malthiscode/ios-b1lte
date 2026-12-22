# Ce qu'il y a dans l'image système iOS 27.2 du S10

Relevé du 22 décembre 2026, en comparant le système d'Apple pour l'iPhone 11 (24B119) avec l'image installée sur le téléphone.

| | Système d'Apple | Notre image |
|---|---|---|
| Fichiers | 254 769 | 224 607 |
| Taille | 13,9 Go | 13,1 Go (nos ajouts et les programmes convertis compris) |
| Absents de notre image | | 33 611 fichiers, 5,0 Go |
| Services de fond | 659 | 609, dont 37 aides d'interface rangées ailleurs par Apple |

« Suspect » veut dire : une panne pourrait venir de là. Rien dans cette colonne n'est prouvé, sauf mention contraire.

## Applications

Toutes les applications visibles d'un iPhone sont dans l'image, sauf celles-ci :

| Retirée | Pourquoi | Suspect ? |
|---|---|---|
| Watch (Bridge) | pas de montre | non |
| Traduire (SequoiaTranslator) | retirée pour la place | non, mais elle pourrait revenir |
| SOS par satellite, Diagnostics, DiagnosticsService | matériel absent | non |
| ContinuityCaptureShieldUI | téléphone utilisé comme webcam de Mac | non |
| Fonds d'écran Kaleidoscope, Pride, Unity et Météo | allègement de l'image | possible pour ces fonds-là ; pas pour les autres |

**News** est bien dans l'image. Apple la limite à quatre pays (États-Unis, Royaume-Uni, Australie, Canada), et la région
du téléphone n'est réglée sur aucun d'eux. C'est la cause la plus probable de son absence ; pas encore vérifié en
changeant la région.

## Fichiers du système

| Absent | Taille | Pourquoi | Suspect ? |
|---|---|---|---|
| Contenus préinstallés (`PreinstalledAssetsV2`) | 791 Mo | place | **oui** : des services peuvent les attendre |
| Données de langue (`LinguisticData`) | environ 0,8 Go | place | **oui** : clavier, recherche, dictée |
| Cadrans de montre | 434 Mo | pas de montre | non |
| Mise à jour et firmwares d'Apple | 290 Mo | inutilisables ici | non |
| Images des récompenses de Santé | 194 Mo | place | non, sauf dans Santé et Forme |
| Compilateur GPU d'Apple (`GPUCompiler`) | 120 Mo | notre pilote a le sien | possible |
| Aperçus Pages, Numbers et Keynote | 116 Mo | place | seulement pour ces fichiers |
| Une partie des polices | 158 Mo | place ; les emoji et le chinois sont remplacés par des versions allégées | possible pour un texte manquant |
| Réglages audio des autres modèles | 110 Mo | pas pour cet appareil | non |
| Calcul Metal pour l'IA (GESS, Espresso, MPS) | environ 230 Mo | rien à l'écran ne s'en sert, d'après nos tests | possible dans Photos |
| Photos RAW et filtres Portrait | 160 Mo | matériel absent | possible dans Photos |
| Effets caméra, avatars, voix de Siri | environ 130 Mo | place | possible dans Messages et Siri |
| Sons de l'interface | 37 Mo | place | possible pour les sons manquants |
| Pilotes et firmware de la puce photo d'Apple | 40 Mo | matériel absent | non |
| Langues autres que l'anglais | 352 Mo | place | non, mais le téléphone reste en anglais |

La mémoire du téléphone a de la place pour tout remettre. Ces règles datent de l'époque où l'image devait tenir en mémoire vive.

## Services coupés

| Service | Pourquoi | Effet |
|---|---|---|
| CommCenter et réseau mobile | pas de modem ; plantait en boucle | pas de réseau mobile ; des applications l'attendent |
| Mesure de consommation (`PerfPowerServices`) | occupait un cœur à 100 % | pas de graphiques de batterie |
| Synchronisation iCloud (`syncdefaultsd`) | 32 plantages en 4 minutes | réglages iCloud non synchronisés |
| Rapports de diagnostic (`osanalytics`) | 39 plantages en 4 minutes | pas de rapports Apple |
| Wi-Fi annexe : partage de connexion, liaison directe (AirDrop), statistiques | pas de pilote pour ça | **suspect** pour des attentes ; le Wi-Fi principal, lui, tourne |
| Chien de garde (`watchdogd`) | redémarrerait le téléphone à chaque gros ralentissement | un blocage reste bloqué |
| NFC, Face ID, enclave sécurisée | matériel absent | pas de NFC, ni de Face ID |
| Services caméra d'Apple | remplacés par les nôtres | |
| Mise à jour, sauvegarde, restauration, effacement | dangereux ou inutiles ici | |
| USB audio, réseau et cartes à puce | pas de pilote | |
| Heure par le réseau (`sntpd`) | pas de raison notée ; `timed` est un autre service | à vérifier avec l'horloge |
| Temps d'écran (`ScreenTimeAgent`), connaissances Spotlight | pas de raison notée | **suspect** pour la recherche |

## Services présents mais qui plantent

| Service | Ce qu'on voit | Cause |
|---|---|---|
| Activation (`mobileactivationd`) | s'arrête en boucle | reçoit un dictionnaire à la place d'un texte |
| Calcul de l'espace (`spaceattributiond`) | redémarre sans arrêt | inconnue |

## Ce que je conseille

1. Remettre les contenus préinstallés, les données de langue anglaises et françaises, les polices et les sons.
2. Remettre aussi le français dans l'interface.
3. Regarder ensuite les services un par un, en commençant par `ScreenTimeAgent` et Spotlight.

Cela demande de réécrire l'image système du téléphone, ce qui est plus long qu'un flash habituel.

Règles appliquées : `darwin/tools/select-system.py`, `darwin/tools/mkimage26.py` et `userland/userland/mkjobs.py`, dans le
dépôt HakiOS.
