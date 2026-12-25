# Résultats des machines de test

Dernière version du code : **4 machines virtuelles sur 4 réussies, 10 tests sur 10 pour chacune.**

**Où :** machines virtuelles GitHub Actions, Windows Server 2025 (build 26100), 2 cœurs, 8 Go de RAM.
**VRAM :** simulée par de la RAM. Aucun de ces résultats ne vient d'une vraie carte graphique.

## Tests réussis

| Test | VM 1 | VM 2 | VM 3 | VM 4 |
|---|---|---|---|---|
| Écrire, relire et vérifier 300 Mo | ✅ | ✅ | ✅ | ✅ |
| Doublure prête | ✅ | ✅ | ✅ | ✅ |
| Pagefile de 1 Go ajouté, celui d'origine gardé | ✅ | ✅ | ✅ | ✅ |
| RAM pleine, notre pagefile réellement utilisé | ✅ 1023 Mo | ✅ 701 Mo | ✅ 1023 Mo | ✅ 1023 Mo |
| VRAM rendue pendant 60 s, RAM pleine | ✅ | ✅ | ✅ | ✅ |
| VRAM reprise, RAM pleine | ✅ | ✅ | ✅ | ✅ |
| Programme tué, 1re fois : reprise en | ✅ 0,2 s | ✅ 0,9 s | ✅ moins de 0,1 s | ✅ 3,6 s |
| Programme tué, 2e fois : reprise en | ✅ 0,7 s | ✅ moins de 0,1 s | ✅ 1,1 s | ✅ 1,2 s |
| Programme tué, 3e fois : reprise en | ✅ 1,0 s | ✅ 0,5 s | ✅ 0,8 s | ✅ 0,5 s |
| Toutes les données exactes à la fin | ✅ | ✅ | ✅ | ✅ |

## Exactitude des données
Un programme remplit la RAM, puis relit et réécrit chaque page en boucle pendant que tous les tests ci-dessus se déroulent.

| | VM 1 | VM 2 | VM 3 | VM 4 |
|---|---|---|---|---|
| Mémoire remplie | 5343 Mo | 5380 Mo | 5312 Mo | 5337 Mo |
| Pages de 4 Ko contrôlées | 1 367 808 | 1 377 280 | 1 359 872 | 1 366 272 |
| Passages complets | 125 | 35 | 136 | 16 |
| **Pages fausses** | **0** | **0** | **0** | **0** |

## Temps de réponse
> [!NOTE]
> Ces chiffres **ne prouvent pas un gain de vitesse**. La « VRAM » est ici de la RAM, et le SSD est celui d'une machine partagée.
> Ils montrent surtout ce que coûte le trajet par le client iSCSI : 30 à 83 µs, à quoi s'ajoutera le temps d'une vraie carte graphique.

Lecture de 4 Ko au hasard, valeur médiane sur 5000 lectures :

| | VM 1 | VM 2 | VM 3 | VM 4 |
|---|---|---|---|---|
| Notre disque, VRAM simulée | 42 µs | 83 µs | 30 µs | 44 µs |
| Notre disque, VRAM rendue (SSD seul) | 182 µs | 257 µs | 184 µs | 254 µs |
| SSD de la machine, sans notre disque | 122 µs | 143 µs | 148 µs | 190 µs |

VRAM rendue à un jeu : c'est plus lent que le SSD utilisé directement, à cause du trajet en plus.

## Ce qui n'a pas marché
- **Retirer le pagefile sans redémarrer** : refusé par Windows sur les 4 machines.
- **Tuer le programme sans doublure** : Windows se fige, 2 fois sur 2.
- **Les versions précédentes** ont figé Windows deux fois, même avec la doublure. Voici tous les essais :

| Essai | Machines avec doublure | Ce qui a changé ensuite |
|---|---|---|
| 1 | 1 réussie sur 1 | |
| 2, même code | 0 réussie sur 1, figée RAM pleine | Le programme n'attend plus le SSD pour répondre |
| 3 | 2 réussies sur 3, une figée à la reprise de la VRAM | La VRAM se reprend sans suspendre les réponses |
| **4, dernière version** | **4 réussies sur 4** | |

Quatre réussites sont encourageantes, mais trop peu pour garantir que le blocage ne reviendra jamais.
[Refaites l'essai](../essais.md) et partagez votre résultat.

## Fichiers bruts

| Fichiers | Contenu |
|---|---|
| [VM 1](essai-4-normal-1.txt), [VM 2](essai-4-normal-2.txt), [VM 3](essai-4-normal-3.txt), [VM 4](essai-4-normal-4.txt) | Essai 4, dernière version |
| [Machine 2](essai-3-normal-2.txt), [machine 3](essai-3-normal-3.txt) | Essai 3. La machine 1 s'est figée, elle n'a rien pu enregistrer |
| [Sans doublure](essai-2-sans-doublure.txt) | Essai 2. Le fichier s'arrête juste avant que Windows se fige |
| [Composants](composants.txt) | Pilotes chargés, signatures, et ce qui se retire sans redémarrer |

Les autres relevés des essais 1 et 2 n'ont pas été conservés en fichier : ils sont résumés dans le [journal](../../JOURNAL.md).
Dans les fichiers de l'essai 4, le temps « VRAM reprise en ... ms » est faux : chronomètre lu trop tôt, corrigé depuis.
