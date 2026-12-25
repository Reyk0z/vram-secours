# Refaire les essais

> [!CAUTION]
> Ne lancez jamais `disque.exe` ou `outils.exe` sur votre PC. Utilisez GitHub Actions ou une machine jetable.

## Essai rapide sous Linux
Il vérifie les données, la libération de la VRAM et la reprise par la doublure. Il ne touche pas à la configuration du système.

```sh
gcc -O2 -pthread -o disque src/disque.c src/vram_simulee.c
python3 tests/essai_local.py ./disque
```

Dernière ligne attendue : `ESSAI LOCAL REUSSI`.

## Essais Windows sur GitHub Actions
1. Copiez le dépôt sur votre compte GitHub (bouton **Fork**).
2. Ouvrez l'onglet **Actions** et activez les workflows.
3. Choisissez **Etape A (VRAM simulee)**, puis **Run workflow**.
4. Quatre machines démarrent. Comptez une dizaine de minutes.
5. Lisez `resultats.txt` dans les fichiers joints à l'essai.

Les machines sont effacées à la fin. Dans un dépôt privé, les minutes sont décomptées de votre quota.

## Lire les résultats
- `[REUSSI]` ou `[ECHEC]` : le test et sa raison.
- `[MESURE]` : une observation, ni réussie ni ratée.
- Un essai qui s'arrête sans ligne `FIN` : la machine s'est probablement figée.
- `DONNEES EXACTES` : toutes les pages relues étaient justes.
