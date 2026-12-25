/* vram.h - la memoire de la carte graphique, vue par le reste du programme.
 * vram_simulee.c : RAM ordinaire (etape A). Une version Nvidia viendra en B.
 *
 * La zone est PARTAGEE entre le programme principal et sa doublure : elle survit
 * tant que l'un des deux la tient. En B il faudra prouver qu'une vraie VRAM sait
 * le faire (ressource partagee Direct3D 12) : ici ce n'est qu'une hypothese. */
#ifndef VRAM_H
#define VRAM_H
#include <stdint.h>
const char *vram_nom(void);
int  vram_reserve(uint64_t octets, int port, int neuve);   /* 0 = reussi */
void vram_libere(void);
int  vram_ecrit(uint64_t ou, const void *d, uint32_t n);
int  vram_lit(uint64_t ou, void *d, uint32_t n);
#endif
