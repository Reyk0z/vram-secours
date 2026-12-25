# vram-secours

**Votre carte graphique a plusieurs gigaoctets de mémoire qui dorment. Ce projet les met au service de Windows quand la RAM est pleine.**

Sans pilote à installer, sans rien perdre si un jeu réclame la carte graphique, et avec un programme de relève en cas de panne.
Un projet de Reyk0z.

## Ce qui fonctionne déjà
Validé sur 4 machines Windows sur 4 avec la dernière version, avec une carte graphique simulée :

| | Résultat |
|---|---|
| Windows accepte le disque et y place vraiment un pagefile de 1 Go | ✅ |
| Aucun pilote ajouté : seul le client iSCSI de Windows, signé par Microsoft, est utilisé | ✅ |
| La mémoire graphique est rendue puis reprise avec la RAM pleine, sans perdre de données | ✅ |
| Programme tué brutalement : la doublure reprend le disque | ✅ 12 fois sur 12 |
| Environ 1,37 million de pages contrôlées par machine | ✅ aucune erreur |

➡️ [Tous les résultats, machine par machine](docs/resultats)

> [!WARNING]
> **Prototype en cours de développement, pas encore pour votre PC de tous les jours.**
> La carte graphique est simulée pour l'instant, et une erreur peut figer Windows. Essayez-le sur GitHub Actions ou sur une
> machine de test, jamais avec un jeu protégé par un anti-triche. Fourni sans garantie.

## L'idée
Le SSD garde toujours une copie de tout. La mémoire graphique (VRAM) sert d'accélérateur.

- **Écriture** : la donnée va en VRAM et dans un petit journal en RAM. Windows reçoit sa réponse tout de suite, la copie sur le SSD suit.
- **Lecture** : depuis la VRAM. Si elle a été rendue, depuis le SSD.
- **La VRAM se rend à tout moment**, sans rien perdre.
- **Une doublure** déjà prête reprend le disque si le programme principal meurt.

L'étude préalable n'a trouvé aucun autre projet Windows réunissant ces quatre points.

## Pour qui
Les PC avec peu de RAM et une carte graphique inoccupée : un portable pour travailler, beaucoup d'onglets ouverts,
de la RAM soudée qu'on ne peut pas augmenter.

## La suite

| Étape | État |
|---|---|
| 0. Analyse de l'existant | ✅ Faite |
| 1A. Faisabilité, carte graphique simulée | ✅ Réussie |
| 1B. Vraie carte Nvidia : fonctionnement et vitesse face au SSD | ➡️ Prochaine étape |
| 2. Activation en un clic, retour automatique de la VRAM quand un jeu démarre | À venir |
| 3. AMD et Intel | À venir |

L'étape 1B dira si le gain est réel sur un vrai PC. **Vous avez une carte Nvidia et une machine de test ? Votre aide est la bienvenue.**

## Bon à savoir
- Une fois le pagefile ajouté, il faut redémarrer pour le retirer. Rien n'est enregistré de façon permanente.
- La doublure est indispensable : sans elle, tuer le programme fige Windows.
- Essais faits sur Windows Server 2025. Windows 11 sur PC (x64) reste à essayer.
- Le gain de vitesse n'est pas encore mesuré : c'est le but de l'étape 1B.

## Documentation
- [Le projet étape par étape](docs/etapes.md) : ce qui a été fait, les échecs compris
- [Comment ça marche](docs/fonctionnement.md) : le parcours d'une donnée, et ce qui se passe en cas de panne
- [Refaire les essais](docs/essais.md) : sans risque pour votre PC
- [JOURNAL.md](JOURNAL.md) : notes brutes, essai par essai
- [Résultats des machines de test](docs/resultats), avec les fichiers bruts

## Participer
Vous avez fait un essai, trouvé un bug ou eu une idée ? Ouvrez une **issue** : des modèles vous guident.
Le plus utile aujourd'hui serait la prise en charge d'une vraie carte Nvidia. Voir [CONTRIBUTING.md](CONTRIBUTING.md).

## Contenu du dépôt

| Fichier | Rôle |
|---|---|
| `src/disque.c` | Le disque : serveur iSCSI local, VRAM, journal, copie sur le SSD |
| `src/vram_simulee.c`, `src/vram.h` | La VRAM simulée, et l'interface à remplir pour une vraie carte |
| `src/partage.h` | Mémoire commune au programme et à sa doublure |
| `src/plateforme.h` | Différences entre Windows et Linux |
| `src/outils.c` | Outils de test : pagefile, remplissage de la RAM, mesure des délais |
| `tests/essai_local.py` | Essai rapide sous Linux |
| `tests/etape-a.ps1` | Essais Windows. Refuse de tourner hors de GitHub Actions |
| `verif/composants.ps1` | Relevé des composants Windows et de leurs signatures. Même refus |
| `releve-pc.ps1` | Relevé d'un PC, en lecture seule |

## Projets qui ont ouvert la voie
[GpuRamDrive](https://github.com/prsyahmi/GpuRamDrive), [VRAMDISK](https://github.com/ActiveTK/VRAMDISK) (premier pagefile en VRAM
trouvé sous Windows, expérimental), [GpuRamDriveVk](https://github.com/Lyky35/vkgpuramdisk),
[nbd-vram](https://github.com/c0dejedi/nbd-vram) et [USM](https://github.com/kha333n/usm) sous Linux.
[nasdisk](https://github.com/ZaidQureshi/nasdisk) a documenté la façon dont Windows se reconnecte à un disque iSCSI local.
Aucun code de ces projets n'est repris ici.

## Licence
[MIT](LICENSE), copyright (c) 2026 Reyk0z.
