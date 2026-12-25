# JOURNAL - VRAM comme mémoire de secours sous Windows 11

Règle : chaque entrée dit **où** la chose a été faite (cloud Linux, A simulé, B PC loué, C mon PC)
et si c'est **lu**, **mesuré** ou **supposé**.

## 2026-12-25 - Phase 0 : analyse

### Environnement d'analyse
- Serveur Linux (Ubuntu 24.04) dans le cloud. Ni le MacBook, ni le PC Windows. Aucun accès aux deux.
- GitHub : dépôts publics lisibles. Aucun compte GitHub relié, donc dépôt privé pas encore créé.

### Tests exécutés
**Aucun test de VRAM ni de pagefile.** Tout ce qui suit vient de la lecture de code et de pages web.

`releve-pc.ps1` : écrit, relu, contrôle automatique (pas de commande qui modifie, parenthèses équilibrées).
**Jamais exécuté** : PowerShell n'est pas disponible sur ce serveur.

### Projets étudiés (code lu)

| Projet | Version lue | Système | Accès VRAM | Disque vu par le système | Licence |
|---|---|---|---|---|---|
| prsyahmi/GpuRamDrive | 406f738, 2021-04-27 | Windows | CUDA ou OpenCL | pilote ImDisk | MIT |
| ActiveTK/VRAMDISK | ba54766, 2026-12-15 | Windows | CUDA (Nvidia seul) | WinFsp (fichiers), WinSpd (pagefile) | MIT |
| Lyky35/vkgpuramdisk = GpuRamDriveVk | 1998777, 2026-10-22 | Windows | Vulkan (toutes marques) | WinSpd | MIT |
| c0dejedi/nbd-vram | e2f1144, 2026-07-17 | Linux | CUDA | nbd (noyau Linux) | MIT |
| kha333n/usm | 089c729, 2026-11-25 | Linux | CUDA | ublk (noyau Linux) | MIT |

Briques Windows :

| Brique | Rôle | État | Licence |
|---|---|---|---|
| ImDisk | pilote disque | gère la notification « pagefile », mais son auteur le déconseille sur Windows récent | mixte, dont GPL |
| Arsenal Image Mounter | pilote disque | actif | AGPLv3 ou commerciale |
| WinSpd | pilote disque | bêta, dernier commit 2020-12-22 | GPLv3 + exception logiciels libres |
| Initiateur iSCSI Microsoft | pilote disque **intégré à Windows** | rien à installer comme pilote | Windows |
| swapadd | ajoute un pagefile à chaud | **aucune commande de retrait** | MIT |
| sephiron99/iscsi-target-server | serveur iSCSI local | 2026-10-17 | GPLv3 |
| ZaidQureshi/nasdisk | serveur iSCSI local | 2026-12-24 | MIT / Apache 2.0 |

### Constats
1. **L'idée n'est pas nouvelle sous Windows.** VRAMDISK a un onglet « GPU pagefile » : premiers commits
   le 2026-11-04, fusion le 2026-12-15. Son audit le classe « NOT PAGING_VALIDATED », sans test en RAM pleine,
   et sans retrait possible.
2. **Commit (mémoire promise).** Selon basalt PR #1614 (non fusionnée), sous Windows chaque allocation CUDA
   est aussi comptée en entier dans la mémoire promise. Donc +N Go de pagefile en VRAM pourrait coûter N Go
   de promesse : gain net proche de zéro sur la limite. Mesuré par des tiers, pas par nous. Vulkan et D3D12 : inconnu.
3. **Retrait sans redémarrer** : pas de méthode trouvée.
4. **Arrêt forcé** : dans WinSpd (`stgunit.c`, SpdDeviceExtensionNotifyRoutine), le disque est retiré quand le
   programme meurt. Avec un pagefile dessus, écran bleu probable (supposé, à tester en A).
5. **Blocage (deadlock)** : Microsoft interdit la mémoire paginable aux pilotes qui servent la pagination.
   Un programme ordinaire + CUDA ne garantit pas cela. Linux a mlockall et PR_SET_IO_FLUSHER ; pas
   d'équivalent complet trouvé sous Windows.
6. **Rendre la VRAM sans retirer le pagefile** : possible en théorie. USM recopie la VRAM vers le SSD et continue
   à servir le même disque. À adapter sous Windows.
7. **GpuRamDrive version OpenCL** demande CL_MEM_ALLOC_HOST_PTR : compatible avec les retours disant que
   la version AMD utilise en fait la RAM.

### Vanguard
- Aucune source ne cite ImDisk, WinSpd, WinFsp ou Arsenal, ni comme bloqués ni comme acceptés. **Inconnu**, pas « compatible ».
- Risque de principe (déduction) : un programme qui sert le pagefile peut voir passer la mémoire d'autres
  programmes, donc celle du jeu.

### Décisions
- [proposé] Jamais de pagefile VRAM actif pendant Valorant : redémarrer avant de jouer.
- [proposé] Piste principale : iSCSI intégré à Windows + notre programme, sans pilote tiers.
- [en attente] Relevé du PC.
- [en attente] Accord pour la phase 1.

### Critères d'arrêt proposés pour la phase 1 (un seul suffit pour NO GO)
- A : blocage de Windows quand la RAM est pleine avec un pagefile servi par notre programme.
- B : la limite de mémoire promise n'augmente pas réellement, ou Windows renvoie la VRAM en RAM.
- B : pas plus rapide que le SSD sur les petites lectures de 4 Ko.

### À filmer
- Lancement du relevé sur le PC.
- L'onglet « GPU pagefile » de VRAMDISK : « quelqu'un l'a déjà fait, et personne ne l'a validé ».

### 2026-12-25, suite - Mise en place
- Ordinateur relié : le MacBook (macOS, puce Apple). Pas le PC Windows. Rien modifié sur le MacBook.
- Dépôt Reyk0z/vram-secours : créé public par erreur, passé en **privé** le 2026-12-25.
  Vérifié deux fois : page des réglages, et lecture sans compte refusée.
  Il ne contenait qu'un README pendant qu'il était public.
- Accès du dépôt aux essais automatiques : pas encore fait.
- Relevé du PC : pas encore reçu. Accord pour la phase 1 : pas encore reçu.

## 2026-12-25 - Phase 1, étape A : simulé sur GitHub Actions

Accord reçu pour A, en simulé uniquement.
Accès limité à ce dépôt.

**Où** : machines jetables Windows **Server** 2025 (build 26100, 2 cœurs, 8 Go). Pas Windows 11.
VRAM **simulée** par de la RAM. Le Windows 11 proposé par GitHub est en ARM, sans client iSCSI.

### Méthode retenue
Pistes écartées : ReadyBoost (retiré de Windows 11 depuis 22H2) ; pagefile uniquement en VRAM
(perdu si le programme meurt ou si un jeu réclame la VRAM).
Retenue : SSD toujours complet + VRAM en accélérateur + doublure + client iSCSI de Windows.

### Essais
| Essai | Code | Machines | Résultat |
|---|---|---|---|
| 1 | attend le SSD à chaque écriture | 1 normale | tout réussi |
| 1 | idem, arrêt forcé **sans** doublure | 1 | **Windows figé** quelques secondes après |
| 1 | Windows 11 ARM | 2 | impossible : pas de client iSCSI |
| 2 | idem essai 1 | 1 normale | **Windows figé pendant le remplissage de la RAM** |
| 2 | sans doublure | 1 | **Windows figé** entre 10 et 15 s après |
| 3 | répond sans attendre le SSD, journal partagé | 3 normales | 2 réussies, **1 figée** à la reprise de la VRAM |
| 4 | reprise de la VRAM sans suspendre les réponses | 4 normales | **4 réussies sur 4** |

La réussite de l'essai 1 était de la chance : même code, figé à l'essai 2.
Causes : déduites du moment du blocage et confirmées seulement par la disparition du problème, pas par une analyse de Windows.

### Essai 4, en détail (4 machines sur 4)
- Test 1, écrire, relire, vérifier : réussi, 300 Mo.
- Test 2, pagefile de 1 Go ajouté en gardant celui d'origine : réussi, réellement utilisé (pic 701 à 1023 Mo).
- Test 3, retrait sans redémarrer : **impossible**. Windows refuse la suppression du fichier et la déconnexion du disque.
- Test 4, arrêt forcé : 3 par machine, 12 au total, tous repris par la doublure en 4 s au plus.
  Sur les machines 1 et 3, l'activité était faible à ce moment-là : test moins sévère.
- VRAM rendue pendant 60 s RAM pleine, puis reprise : réussi. Peu de lectures pendant cette minute.
- Environ 1,37 million de pages de 4 Ko contrôlées en boucle par machine : aucune fausse.

### Vitesse : rien n'est prouvé
Lecture de 4 Ko sur ces machines partagées, essai 4 : trajet complet avec VRAM simulée 30 à 83 µs,
SSD direct 122 à 190 µs. Ce SSD est celui de GitHub. Le trajet seul coûte donc déjà 30 à 83 µs,
avant même de parler à une vraie carte graphique. Un bon SSD NVMe peut être aussi rapide : à mesurer en B.

Erreur trouvée : le temps « VRAM reprise en ... ms » de l'essai 4 est faux (chronomètre lu trop tôt). Corrigé ensuite.

### Verdict de l'étape A
Mécanisme **validé en simulé**, avec doublure obligatoire. Ce n'est pas encore un GO.
Restent inconnus : vraie VRAM, mémoire promise, partage de la VRAM avec la doublure, gain réel, Windows 11, Vanguard.

### À filmer
- La page GitHub Actions : l'essai 2 figé, puis l'essai 4 avec quatre coches vertes.

### 2026-12-25 - Relevé des composants (GitHub Actions, Windows Server 2025, VRAM simulée)
Machine unique, une seule mesure. Résultat brut : `docs/resultats/composants.txt`.
- Seul pilote chargé en plus : `msiscsi.sys` (service `iScsiPrt`, « Microsoft iSCSI Initiator Driver »),
  fichier de Windows, signature valide, signataire CN=Microsoft Windows, O=Microsoft Corporation.
- `disque.exe`, notre programme, n'est pas signé. Ce n'est pas un pilote.
- VRAM rendue : restent actifs les 2 programmes, le service MSiSCSI, le pilote, la connexion locale, P: et son pagefile.
  RAM occupée par l'ensemble : environ 160 Mo (RAM libre 5414 Mo, puis 5576 Mo une fois tout retiré).
- Retrait **sans** pagefile : réussi sans redémarrer. Le pilote de Microsoft reste chargé.
- Retrait **avec** pagefile : refusé par Windows, même avec 0 Mo utilisé.
- Rien de permanent : pas de pagefile P: au registre, connexion iSCSI non permanente, service en démarrage manuel.
  Le redémarrage lui-même n'a pas été testé.

Vanguard : aucun cas trouvé de blocage de msiscsi.sys. Riot demande des pilotes de stockage Microsoft et cite
iastorvd.sys, secnvme.sys, solidnvm.sys et asstahci64.sys comme incompatibles. L'article vise les vrais disques,
pas l'iSCSI : favorable, mais pas une preuve.

## 2026-12-25 - Effet attendu sur les FPS de Valorant
- Constat (lu, rien de mesuré sur le PC) : Valorant accède déjà directement à la VRAM ; Riot demande 1 Go de VRAM
  et 4 Go de RAM même pour 144 FPS ; plusieurs guides décrivent un jeu limité surtout par le processeur.
- Conclusion : l'outil VRAM ne peut pas augmenter les FPS de Valorant. **NO GO proposé pour cet objectif.**
  Il reste possible comme projet technique ou vidéo, sans lien avec les FPS.
- Piste bulle WSL2 (navigateur isolé, dépassement en VRAM) : étudiée, non testée, en attente.
- Suite proposée : trouver ce qui limite (processeur, carte graphique ou RAM pleine) avec les courbes du jeu et le relevé.

## 2026-12-25 - Licence et historique
- Décision : licence MIT au nom de Reyk0z.
- Objectif ajouté : publier un projet reconnu. Public visé : PC avec peu de RAM et une carte graphique inoccupée.
- Le dépôt reste privé pour l'instant.
- Documentation complète ajoutée : README avec avertissement, `docs/etapes.md`, `docs/fonctionnement.md`, `docs/essais.md`.
- Retours des autres : modèles de rapport de test, de bug et d'idée, modèle de pull request, `CONTRIBUTING.md`.

## 2026-12-25 - Publication
- Dépôt rendu public.
- Projet présenté sur LinkedIn, avec le schéma `docs/images/vram-secours.png`.
- État annoncé : fonctionne en simulation (4 machines sur 4), jamais essayé sur une vraie carte graphique.
- Post LinkedIn retiré le jour même. Le dépôt reste public.

## 2026-12-25 - Étape B, préparation (GitHub Actions, carte logicielle : la « VRAM » est de la RAM)
Aucun essai sur une vraie carte graphique. Aucun PC loué utilisé pour ces essais.
- Nouveau : accès à la carte graphique par Direct3D 12, dans un programme séparé du disque. Pas de pilote à ajouter.
- Carte seule (écrire, relire, vérifier 1152 Mo) : réussie sur les 5 machines de l'essai 5.
- RAM pleine, sans panne : aucune page fausse relevée.
- Réserver la VRAM consomme autant de mémoire promise (environ 1150 Mo pour 1152). À vérifier sur une vraie carte.
- **Programme tué, RAM pleine : ÉCHEC.** Essai 5 : 1 machine sur 5 va au bout, les 4 autres ne répondent plus.
  Même arrêt aux essais 2 (2 machines sur 3) et 3 (4 sur 5).
- Deux corrections essayées (pages gardées en RAM, carte dans un programme à part) : elles n'ont pas suffi.
- Piste : les machines figées sont celles dont le disque était très lent à ce moment-là. Cause non prouvée.
- Vitesse : aucune conclusion. Le disque de ces machines ralentit en cours de route.
- Décision : **NO GO pour un PC personnel et pour une location** tant que ce défaut n'est pas corrigé.
