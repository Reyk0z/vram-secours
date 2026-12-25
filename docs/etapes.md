# Le projet étape par étape

> [!NOTE]
> Tout ce qui suit a été obtenu avec une VRAM **simulée**, sur des machines de test.

## Étape 0 : regarder ce qui existe

**Question :** l'idée est-elle nouvelle, et est-elle possible sous Windows ?

1. Cinq projets étudiés, code compris : trois sous Windows, deux sous Linux.
2. L'idée de base n'est pas nouvelle. VRAMDISK propose un pagefile en VRAM sous Windows depuis fin 2026,
   mais son propre audit le dit non validé, et il ne sait pas le retirer.
3. Quatre obstacles repérés :

| Obstacle | Explication |
|---|---|
| Mémoire promise | Windows pourrait compter la VRAM réservée comme de la mémoire déjà utilisée. Le gain serait alors presque nul. **Toujours à vérifier** |
| Blocage | Windows attend notre programme, qui attend lui-même Windows |
| Retrait | Un pagefile ne s'enlève pas sans redémarrer |
| Panne | Si le programme meurt, le disque et son pagefile disparaissent |

## Étape 1A : essayer en simulé

**Où :** des machines Windows Server 2025 jetables de GitHub Actions (2 cœurs, 8 Go de RAM).
**Comment :** de la RAM verrouillée joue le rôle de la VRAM.

### Le choix de départ
- ReadyBoost aurait pu servir de base, mais il a été retiré de Windows 11.
- Un pagefile seulement en VRAM perd tout à la première panne.
- Choix retenu : SSD toujours complet, VRAM en accélérateur, doublure, et client iSCSI de Windows.

### Essai 1 : ça marche... par chance
La machine normale réussit tout. Sans doublure, Windows se fige quelques secondes après l'arrêt forcé.
Sur Windows 11 ARM, impossible d'essayer : le client iSCSI n'y est pas.

### Essai 2 : Windows se fige
Même code, autre résultat : Windows se bloque pendant le remplissage de la RAM.
**Cause probable :** le programme attendait le SSD avant de répondre, et le système de fichiers attendait une page rangée chez nous.
**Correction :** répondre tout de suite, copier sur le SSD ensuite, et garder les copies en attente dans un journal partagé avec la doublure.

### Essai 3 : deux machines sur trois
Le remplissage passe partout. Une machine se fige au moment de reprendre la VRAM, RAM pleine.
**Cause probable :** les réponses à Windows étaient suspendues pendant la réservation.
**Correction :** réserver la VRAM sans suspendre les réponses.

### Essai 4 : quatre machines sur quatre

| Test | Résultat |
|---|---|
| Écrire, relire, vérifier 300 Mo | Réussi |
| Ajouter un pagefile de 1 Go en gardant celui d'origine | Réussi, réellement utilisé |
| Rendre la VRAM 60 s avec la RAM pleine, puis la reprendre | Réussi |
| Tuer le programme, trois fois par machine | 12 reprises sur 12 par la doublure |
| Contrôler environ 1,37 million de pages par machine | Aucune fausse |
| Retirer le pagefile sans redémarrer | **Impossible** |

Quatre succès ne suffisent pas à dire que le blocage n'arrivera plus. Les causes sont déduites du moment du blocage
et de sa disparition, pas d'une analyse interne de Windows.

### Relevé des composants
Le seul pilote chargé en plus est `msiscsi.sys`, livré avec Windows et signé par Microsoft.
Sans pagefile, tout se retire sans redémarrer. Avec pagefile, Windows refuse.

## Ce que l'étape 1B doit encore montrer
- **La vitesse.** Le trajet seul prend 30 à 83 µs par lecture de 4 Ko sur ces machines, sans vraie carte graphique.
  Un bon SSD NVMe peut faire aussi bien.
- Le fonctionnement sur une vraie VRAM, et son partage avec la doublure.
- Le comportement sur Windows 11, sur un PC réel, ou avec un anti-triche.

## Étape 1B : une vraie carte Nvidia (à faire)
Sur un PC loué, dans cet ordre, avec arrêt au premier échec :
1. La limite de mémoire de Windows augmente-t-elle vraiment ?
2. La VRAM reste-t-elle en VRAM, ou Windows la renvoie-t-il en RAM ?
3. La doublure peut-elle hériter de la VRAM ?
4. Refaire tous les tests de l'étape 1A.
5. Comparer la vitesse à celle du SSD, cinq fois chacun.

**Verdict :** GO, NO GO, ou plan B.

## Étape 2 : le prototype (seulement si GO)
1. Ligne de commande : activer, désactiver, état.
2. Retour automatique de la VRAM quand un jeu démarre.
3. Interface en un clic.
4. AMD et Intel, sans doute avec Vulkan.
