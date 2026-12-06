# B1L-0386 — Menu de démarrage iOS 26 / macOS 27 (étape M3 du double démarrage)

Plan complet : `docs/macos/dual-boot.md`. Set `b2l-metal-v169`, `--no-libs`.

## Changements

- **Menu** (`uefi/XnuLoader/BootMenu.h/.c`, `BootMenuDraw.c`, `BootMenuEfi.h/.c`) : nouvelle entrée **« Boot macOS »**
  (« Start macOS 27 (test) ») en deuxième position, sans icône pour l'instant. Le compte à rebours lance **toujours iOS** :
  un choix macOS mémorisé place seulement le curseur.
- **Charge utile** (`BootPayload.c/.h`) : `B2lLoadBootPayload(Which, …)`. `Which = 1` saute au second bloc `B2LXNU02`,
  aligné sur la page, juste après le noyau iOS. S'il manque, message « no macOS payload » et retour au menu sans
  compte à rebours ; **jamais de repli sur iOS**.
- **Ligne de commande macOS** (`XnuLoader.c`) : `-v debug=0x14e serial=3 cpus=8 keepsyms=1 -enable_kprintf_spam
  rd=b2l-userdata b2l_root_off_gib=64 b2l_root_gib=64 b2l_root_rw=1 b2l_unsealed_root=1 b2l_arm64e_compat=1
  b2l_pacga_siphash=1 b2l_pacga_pair=1 cs_enforcement_disable=1 b2l_system_log=1 b2l_diag=1 exception_log_max_pid=4096`
  (sans `b2l_native_cache`, ni `b2l_userspace_bootstrap`, ni `launchd_unsecure_cache`). Celle d'iOS est inchangée.
- **Empaquetage** (`scripts/package-boot.py --kernel-macos`, `--verify` contrôle aussi le second bloc) et
  **`b1l-tools/b1l-build.sh --macos-kernel=CHEMIN`**.
- **Noyau iOS** recompilé avec les changements de M2 (tranche USERDATA, inactive sans les options).
- XnuLoader et FD reconstruits dans `mu-work-b1l-touch` (recette de B1L-0324). Anciens : `saved-builds/fd-before-macos-m3/`.
- Sauvegardes : `.before-macos-m3` (XnuLoader, `package-boot.py`, `tests/boot_menu_test.c`), `b1l-build.sh.before-0386`.

## Tests

`scripts/test-loader.sh` : tout passe, dont le menu à 5 entrées (macOS sélectionnable, compte à rebours → iOS même
avec macOS mémorisé) et le dessin.

## Image

`out/b1l-metal-0386/boot.img`, 49 995 384 octets sur 57 671 680 (BOOT), SHA-256 `8f6acf28…31827bce`.
Second bloc à l'octet 27 035 968, noyau macOS 22 959 096 octets. SYSTEM-OK (8 blocs), **BOOT-OK** (relecture identique).

## À vérifier

- Au démarrage : 5 cartes lisibles, iOS démarre seul après 5 s comme avant.
- Choisir « Boot macOS » : le noyau doit se charger (adresse `0xfffffe0007004000`) puis **ne trouver aucune racine**,
  car la tranche USERDATA n'est pas encore écrite (M5). Attendu : `B2L UFS: USERDATA slice … rejected`, ou HFS invalide
  à 64 Gio, puis attente de la racine. Maintenir Power pour redémarrer.

## Résultat

Flashé (BOOT-OK, relu `8f6acf28…` aussi depuis TWRP). Redémarrage depuis TWRP : **iOS démarre seul** par le compte à
rebours. Console USB après 142 s, `ps` ≈ 290 processus (launchd, SpringBoard, backboardd). Menu à **5 cartes vu par le propriétaire**. Entrée macOS
**pas encore essayée** (le noyau macOS s'arrêtera faute de racine tant que M5 n'est pas fait).
