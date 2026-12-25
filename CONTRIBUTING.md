# Contribuer

> [!CAUTION]
> Ce prototype peut figer Windows. N'essayez que sur GitHub Actions, une machine virtuelle ou un PC dédié aux tests.

## Partager un résultat ou signaler un problème
Onglet **Issues**, puis **New issue** :
- **Rapport de test** : un essai, réussi ou non.
- **Bug** : une erreur dans le code ou la documentation.
- **Idée ou question** : tout le reste.

Retirez vos informations personnelles avant d'envoyer.

## Ce qui aiderait le plus
1. **Une vraie VRAM Nvidia.** Le code actuel ne sait utiliser que la VRAM simulée. Il faut écrire un fichier qui remplit
   les fonctions de `src/vram.h`, comme le fait `src/vram_simulee.c`.
2. **La mémoire promise.** Mesurer si réserver de la VRAM réduit d'autant la limite de mémoire de Windows.
3. **Windows 11 x64**, dans une machine virtuelle.
4. **Plus d'essais** : quatre réussites ne suffisent pas.
5. **AMD et Intel**, sans doute avec Vulkan.

## Proposer du code
1. Copiez le dépôt (**Fork**) et créez une branche.
2. Faites un seul changement à la fois.
3. Lancez l'essai rapide : voir [docs/essais.md](docs/essais.md).
4. Ouvrez une **pull request** et remplissez le modèle.

## Règles du projet
- Dire où chaque essai a été fait, et si la VRAM était simulée.
- Pas de chiffre sans mesure. Un échec se note comme une réussite.
- Aucun pilote non signé.
- Ne rien contourner : ni anti-triche, ni Secure Boot, ni antivirus.

Les contributions sont publiées sous la licence [MIT](LICENSE) du projet.
