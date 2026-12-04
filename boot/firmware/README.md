# boot/firmware — le firmware UEFI (Mu-Silicium) dans lequel tourne le XnuLoader

- `mu/` : nos changements à Mu-Silicium `a8ca6f0d`, sous forme de patches par thème et de fichiers ajoutés
  (pilotes `B2LTouchDxe`, `B2LSehDxe`… de `beyond1ltePkg`, `HsI2cLib`, `PlatformUfsLib`, logo HakiOS).
- `mu-basecore/` : notre changement au sous-module `Mu_Basecore` `762a65da` (`ArmGicV2Dxe.c`).
- `python3 tools/srctree.py boot/firmware/mu assemble` reconstruit l'arbre ; `export` y relit les changements.

Avant le refactor, ces changements n'existaient que dans `~/Developer/s10-port/mu-work-b1l-touch`, non commités.
`beyond2ltePkg/` (S10+) y figure encore, et le build actuel utilise `beyond1ltePkg/`.
Les images BMP de `SiliciumPkg/Include/Resources` sont le logo HakiOS : licence à vérifier avant toute publication.
