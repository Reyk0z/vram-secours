# Comment ça marche

> [!NOTE]
> La VRAM est simulée pour l'instant. À essayer uniquement sur une machine de test.

## Le parcours d'une donnée

```mermaid
flowchart LR
  W[Windows<br>pagefile sur P:] --> I[Client iSCSI<br>msiscsi.sys, Microsoft]
  I -->|127.0.0.1| D[disque.exe]
  D --> V[VRAM]
  D --> J[Journal en RAM<br>64 Mo]
  J -->|en arriere-plan| S[Fichier sur le SSD]
  D2[Doublure] -.partage.- V
  D2 -.partage.- J
```

1. Windows écrit une page sur P:, comme sur un disque ordinaire.
2. Son client iSCSI l'envoie à `disque.exe`, sur le même PC. Rien ne sort sur le réseau.
3. Le programme la range en VRAM et dans le journal, puis répond à Windows.
4. Un second fil d'exécution copie le journal sur le SSD, dans l'ordre.
5. À la lecture, la page vient de la VRAM, sans passer par le SSD.

## Pourquoi ne pas attendre le SSD
Pour écrire un fichier, Windows peut avoir besoin d'une page rangée dans notre propre pagefile.
Si on attend l'écriture pour répondre, chacun attend l'autre et tout se fige.

## Quand il se passe quelque chose

| Événement | Ce qui se passe |
|---|---|
| Un jeu a besoin de la VRAM | Commande `liberer` : la VRAM est rendue, le SSD prend le relais. La détection automatique n'existe pas encore |
| Le programme principal meurt | La doublure reprend le journal et la VRAM. Windows se reconnecte seul |
| Le programme **et** la doublure meurent | **Windows se fige.** Il faut redémarrer |
| Le journal est plein | Les écritures attendent une place, les lectures continuent |
| Le PC redémarre | Rien n'est enregistré de façon permanente, donc P: ne devrait pas revenir. Le redémarrage lui-même n'a pas été testé |

## Ce qui reste actif quand la VRAM est rendue
Les deux programmes, le service et le pilote iSCSI de Microsoft, le disque P: et son pagefile.
Environ 160 Mo de RAM, mesurés une seule fois.

## Limites connues
- Le programme n'est pas signé.
- Il peut voir passer la mémoire d'autres programmes, puisque Windows la range chez lui. Elle n'est pas chiffrée.
- Le port de commande, limité au PC lui-même, n'a pas de mot de passe.
- Le client iSCSI n'existe pas dans Windows 11 ARM.
