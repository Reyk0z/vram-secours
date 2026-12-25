/* vram_simulee.c - SIMULATION : la "VRAM" est de la RAM ordinaire.
 * Ne prouve ni la vitesse, ni le fonctionnement sur une vraie carte graphique. */
#include "partage.h"
#include "vram.h"

static zone_t zone;

#ifdef PANNES   /* essai : une carte qui repond trop tard une fois sur PANNES, en laissant n'importe quoi derriere elle */
static int en_retard(uint8_t *p, uint32_t n) {
    static uint32_t x = 1;
    x = x * 1103515245u + 12345u;
    if ((x >> 8) % PANNES) return 0;
    if (p) memset(p, 0xEE, n);
    return 1;
}
#else
#define en_retard(p, n) 0
#endif

const char *vram_nom(void) { return "SIMULEE (RAM)"; }

uint64_t vram_ram(uint64_t octets) { return octets; }

int vram_reserve(uint64_t octets, int port, int neuve, uint32_t numero) {
    char nom[64];
    (void)numero;
    snprintf(nom, sizeof nom, "vram-secours-%d-vram", port);
    return zone_ouvre(&zone, nom, octets, neuve);
}

void vram_libere(void) { zone_ferme(&zone); }
int  vram_rendue(int ms) { (void)ms; return 1; }

int vram_ecrit(uint64_t ou, const void *d, uint32_t n) {
    if (!zone.p || ou + n > zone.n) return -1;
    if (en_retard((uint8_t *)zone.p + ou, n)) return 1;
    memcpy((uint8_t *)zone.p + ou, d, n);
    return 0;
}

int vram_lit(uint64_t ou, void *d, uint32_t n) {
    if (!zone.p || ou + n > zone.n) return -1;
    if (en_retard(NULL, 0)) return 1;
    memcpy(d, (uint8_t *)zone.p + ou, n);
    return 0;
}

void vram_herite(void) { }
int  vram_ouvrier(uint64_t octets, int port, uint32_t numero) { (void)octets; (void)port; (void)numero; return 1; }
