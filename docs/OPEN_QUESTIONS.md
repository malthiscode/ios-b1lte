# Questions ouvertes

- **Licence du port** : il n'y a pas de LICENSE à la racine. Le code noyau dérive de xnu, donc l'APSL-2.0 s'impose. Faut-il
  aussi MIT pour les outils et la doc, comme REF_KERNEL ? (décision du propriétaire)
- **Numéro de série du téléphone** dans l'historique de `b1l` (`docs/build-0053.md`, 0064, 0065, 0068, 0069…) : à retirer de
  la doc de la branche refactor. L'historique local le garde ; ne jamais pousser ces commits.
- **Reconstruction du noyau** : quel est l'ordre d'application voulu des patches 0100..0113 et des fichiers d'Apple copiés en
  entier dans `xnu-overlay/` ? Aujourd'hui, seul le `xnu/` modifié à la main fait foi.
- **Warnings du compilateur** : le build de production passe `CWARNFLAGS=-w CXXWARNFLAGS=-w`. Le nombre réel de warnings
  n'est donc pas connu (voir `perf/BASELINE.md`).
