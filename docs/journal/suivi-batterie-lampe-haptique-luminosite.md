# Suivi : batterie, lampe torche, vibreur, luminosité

Brief : `prompt-session-haptique-lampe-batterie.md`. Une fonction n'est réussie que si le propriétaire l'a vue ou sentie dans iOS.

## État
| Fonction | Étape | Build | État |
|---|---|---|---|
| Batterie | 1. lecture seule jauge + chargeur, journal | 0354 | **marche** : 96,85 % contre 96 % sous TWRP, câble suivi |
| Batterie | 2. source d'énergie IOKit (powerd, SpringBoard) | 0355 | **réussi** : vrai pourcentage vu dans iOS par le propriétaire |
| Batterie | 3. température par l'ADC | — | à faire |
| Lampe | 1. lecture S2MPB02 + 2. allumage 1 s au démarrage | 0356 | **réussi** : vue allumée par le propriétaire |
| Vibreur | 1. lecture MCONFIG et broches | 0356 | fait |
| Vibreur | 2. moteur PWM + /dev/hakios-haptic + /product/haptics (iOS) | 0357 / 0358 | 0357 : rien (lecture sans prise du bus) ; 0358 : rien ; 0359 : **impulsion sentie**, rien dans iOS ; 0360 (nœud haptics complet) : flashé, non testé |
| Luminosité | 2. service AppleARMBacklight, demandes seulement notées | 0361 / 0362 | 0361 : backboardd plante (SIGSEGV), panique ; 0362 : service coupé ; 0363–0364 : backlight-control sur AppleCLCD = iOS très lent, aucune valeur reçue ; 0365 : retiré ; 0366–0369 : plantages CoreBrightness corrigés ; **0370 : curseur reçu par le noyau (brightness-nits)** |
| Luminosité | 3. DCS à la dalle : AOR moyen 3 s puis retour | 0371 | baisse vue, mais le journal montre que rien n'est parti (mauvais test d'état PLL) : non prouvé |
| Luminosité | 4. curseur relié (fondu, plancher, valeur NVRAM au démarrage) + état DSIM corrigé | 0372 / 0373 | 0372 : **le curseur change la luminosité** (vu), mais une partie du curseur ne fait rien ; 0373 : tout le curseur (échelle log, AOR 0x0BC9..0x0014) : **réussi** (« Tout marche »), publié (ios-b1lte `f508a54`) |
| USB | 1. sonde en lecture seule (PMU, CMU, DWC3, PHY) | 0374 / 0375 | 0374 : mauvais test d'alimentation (inventé) ; 0375 : **lu** (DWC_usb31 1.10a, mode device, PHY éteint) |
| USB | 2. PHY + DWC3 device, port série CDC-ACM (pilote de Jesvi-iOS, APSL) : journal noyau + console | 0376 | **réussi** : `/dev/cu.usbmodem01` sur le Mac (1209:0001), journal en direct, console répond (`uptime`). Lien venu 2 à 3 min après le démarrage, sans doute au rebranchement du câble (à confirmer) |
| USB | 3. journaux os_log des programmes par le port série (AMFI bit 8 + OS_ACTIVITY_DT_MODE + stderr → USB) ; console ps/kill/pkill | 0377 | **réussi** : 687 lignes de 20 programmes en 2 min (Réglages compris), sans perte |
| USB | 4. outil complet (`b2l-usb.py`) : capture d'écran, toucher et boutons, fichiers en root (get/put CRC), apps (agent SpringBoard v8), sideload `.ipa` | 0378 | **en partie** : fichiers, toucher, boutons, apps, ouverture d'apps et d'URL, sideload de B2LHello OK ; la capture fige le lien si le Mac ferme le port en plein envoi ; `lsreset` relance SpringBoard |
| USB | 5. corrections : abandon d'envoi à la fermeture du port, console 1024 caractères, `lsreset` sur lsd seul, agent v9 | 0379 | en cours |
| USB | 7. UI perf (B2L Diag, `b2l-usb.py uiperf`) : 10 phases d'usage, processus et services par phase ; images vraiment affichées (`kern.redwood.b2l_fb_swaps`) | 0382 | **réussi** : écran 58 i/s sur les listes, mais 17 i/s sur la calculatrice et 9 i/s sur les pages en verre (l'app croit 54-59) ; 0384 : −84 % d'appels système dans backboardd, mais même nombre d'images : le verre est limité par le GPU (~195 passes par image) ; 0385 : les trous du GPU viennent de backboardd (rien en file), pas du noyau ; l'interruption GPU marche mais n'aide pas (laissée éteinte) → reste : moins de passes par image ([ui-perf.md](ui-perf.md)) |
| USB | 6. shell root par le port série | — | à faire si besoin |

## Faits établis
- Références Samsung téléchargées (accord du propriétaire) : `~/Developer/s10-port/ref-samsung/k9820-pilotes-a412cfaf/`, 47 fichiers, LineageOS android_kernel_samsung_exynos9820 commit `a412cfaf`. GPL : faits seulement, aucun code copié.
- Bus MAX77705 = hsi2c@15D60000 (USI_CMGP3), broches SCL gpm12-0 et SDA gpm13-0 (pinctrl 0x15C30000, +0x180 / +0x1A0). Jauge 0x36, chargeur 0x69, PMIC 0x66.
- **Choix : I2C par GPIO (bit-bang), pas le contrôleur HSI2C.** L'état des horloges CMGP, du mode USI et des temporisations après S-Boot est inconnu, et il faudrait les écrire. Le bit-bang ne touche que les deux broches. Même choix que les amplis audio (B2LAudio.h) et que Jesvi-iOS pour cette puce.
- Batterie réelle : 3400 mAh dans le DTB du téléphone (le brief dit 3300, d'après un autre DTS) ; `fuelgauge,capacity` 3273 ; fg_resistor 2.
- Référence TWRP (avant 0354) : 100 %, Full, USB, 4329 mV, 210 mA, FullCapNom 2768 mAh, 31,6 °C.
- Registres d'interruption (chargeur 0xB0, PMIC 0x22) effacés à la lecture : jamais lus.
- **La charge s'arrête sous iOS** : état chargeur 0x0B (chien de garde expiré) ~30 s après le démarrage (0354). Le relancer = écrire CNFG_06 dans le chargeur : décision du propriétaire.
- États du chargeur (DETAILS_01[3:0], Samsung `max77705_get_charger_state`) : 0–2 en charge, 3–4 plein, 5–7 pas de charge, 8/A/B décharge.
- **DSIM0** (0371) : mode commande (config 0x04887cff, DSC actif), FIFO vides. `LINK_STATUS3` lit 0 même écran allumé : l'état du PLL est dans le PHY sur le 9820. Chemin DCS prouvé en 0372 : ID dalle `a1 00 13`, AOR S-Boot 0x0440.
