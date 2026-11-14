# Menu de démarrage du chargeur XNU

Le chargeur UEFI (`uefi/XnuLoader`) affiche un menu avant de lancer XNU.

| Touche | Effet |
|---|---|
| Volume + / Volume − | monter / descendre dans le menu |
| Power (appui court, à la relâche) | valider |
| Bixby | arrêter le compte à rebours |
| Volume − maintenu au démarrage | menu sans compte à rebours |
| Volume + maintenu au démarrage | menu, curseur sur « recovery » (il faut encore valider avec Power) |

Entrées :

1. **Démarrer iOS**, choisi automatiquement après 5 s sans touche. Option de build : `-D B2L_MENU_TIMEOUT_S=n` ; 0 veut dire pas de démarrage automatique.
2. **Ne pas démarrer** : le téléphone attend, sans chien de garde. Une touche ramène au menu.
3. **Redémarrer en recovery** : écrit `INFORM3 = 0x12345674` et `SYSIP_DAT0 = 0xFF` dans le PMU (`0x15860000`), puis demande un reset. Ce sont les valeurs du noyau Samsung exynos9820 (`drivers/samsung/sec_reboot.c`, `drivers/soc/samsung/exynos-reboot.c`). **Pas encore testé sur le téléphone.**
4. **Redémarrer** : `ResetSystem(EfiResetCold)`.

## Garanties

- **Échec avant la sortie des services UEFI** (noyau introuvable ou invalide, mémoire, vidéo, carte mémoire finale) : les messages restent à l'écran jusqu'à une touche. Le menu revient ensuite sans compte à rebours, donc un noyau cassé n'est jamais relancé en boucle.
- **Échec après la sortie des services UEFI** : seule la barre de progression peut encore parler. Carré 0 rouge = carte mémoire refusée, carré 1 rouge = sortie refusée. Le processeur s'arrête ; maintenir Power pour redémarrer.
- **Option mémorisée** : c'est une variable UEFI qui place seulement le curseur. Le compte à rebours démarre toujours iOS, donc un « redémarrer » mémorisé ne peut pas tourner en boucle. Sur ce firmware les variables vivent en RAM (`PcdEmuVariableNvModeEnable=TRUE`) : le choix survit à un retour au menu, pas à un redémarrage.
- **Aucune écriture de partition.**
- **Sans clavier ni console**, le chargeur démarre directement, comme avant.

## Tests

- `tests/boot_menu_test.c` (lancé par `scripts/test-loader.sh`) : compte à rebours, navigation, validation, anti-rebond, démarrages forcés.
- Compilation de l'EFI : `scripts/build-efi.sh`, dans une copie de l'espace EDK2 (`cp -c -R` d'un `mu-work-*`), pour ne pas toucher l'EFI qu'utilise `b1l-build.sh`.
