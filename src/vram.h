/* vram.h - la memoire de la carte graphique, vue par le reste du programme.
 * vram_simulee.c  : RAM ordinaire (etape A).
 * vram_carte.cpp  : vraie carte graphique, ou carte logicielle de Windows (etape B).
 *
 * La zone est PARTAGEE entre le programme principal et sa doublure : elle survit
 * tant que l'un des deux la tient.
 *
 * Lecture et ecriture rendent :
 *    0  fait
 *    1  la carte ne repond pas a temps : passer par le journal et le SSD, sans rien abandonner
 *   -1  panne : ne plus se servir de la carte */
#ifndef VRAM_H
#define VRAM_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
const char *vram_nom(void);
uint64_t vram_ram(uint64_t octets);     /* RAM a garder verrouillee pour s'en servir */
int  vram_reserve(uint64_t octets, int port, int neuve, uint32_t numero);   /* 0 = reussi */
void vram_libere(void);                 /* rend la main tout de suite */
int  vram_rendue(int ms);               /* attend que tout soit vraiment rendu ; 1 = oui */
void vram_herite(void);                 /* la doublure prend la suite du disque */
int  vram_ouvrier(uint64_t octets, int port, uint32_t numero);      /* le programme qui parle a la carte */
int  vram_ecrit(uint64_t ou, const void *d, uint32_t n);
int  vram_lit(uint64_t ou, void *d, uint32_t n);
#ifdef __cplusplus
}
#endif
#endif
