# Lire un journal de démarrage

## D'où viennent les journaux

- **Anneau SYSTEM** : le noyau garde ses lignes dans un anneau en mémoire. Un fil les écrit chaque seconde à la fin de la
  partition SYSTEM (`b2l_system_log=1`, `kernel/overlay/osfmk/arm64/b2l_persistent_log.c`). On le relit depuis TWRP,
  en lecture seule. L'anneau tourne : un journal relu tard peut commencer après le démarrage des pilotes.
- **USB série** : une fois iOS démarré, le téléphone est un port série (`/dev/cu.usbmodem*`).
  `b1l-tools/b2l-usb.py log 60` affiche 60 s de journal : les lignes du noyau, et `U NOM| …` pour celles d'un programme.
  Il n'y a pas d'historique : seulement ce qui arrive à partir de maintenant.
- Les lignes de plusieurs CPU peuvent se mélanger caractère par caractère.

## logcheck

```bash
python3 tools/logcheck.py JOURNAL
```

L'outil affiche une ligne par pilote :
- `ok` : une ligne dit que le pilote est monté ;
- `STOPPED` : une ligne dit qu'il a échoué, et l'outil la montre ;
- `disabled` : il est coupé par un boot-arg ;
- `said` : il a écrit des lignes, mais aucune des précédentes.

L'outil dit aussi si le noyau a démarré ou paniqué. Le code de retour vaut 1 en cas d'arrêt ou de panique.

```bash
python3 tools/logcheck.py --against ANCIEN NOUVEAU
```

Cette commande compare deux runs. Le code de retour vaut 1 si un pilote qui était `ok` ne l'est plus. Attention : un
pilote absent d'un journal relu tard n'est pas forcément arrêté.

Les phrases reconnues sont celles des pilotes eux-mêmes, avec le fichier et la ligne dans `tools/logcheck.py`. Si un
pilote change un message, il faut mettre à jour la table. L'outil suit la méthode du `tools/logcheck.py` de
hakios-xnu-kernel (MIT), réécrite pour nos pilotes.
