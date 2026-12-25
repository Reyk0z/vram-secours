/* vram_simulee.c - SIMULATION : la "VRAM" est de la RAM ordinaire.
 * Ne prouve ni la vitesse, ni le fonctionnement sur une vraie carte graphique. */
#include "partage.h"
#include "vram.h"

static zone_t zone;

const char *vram_nom(void) { return "SIMULEE (RAM)"; }

int vram_reserve(uint64_t octets, int port, int neuve) {
    char nom[64];
    snprintf(nom, sizeof nom, "vram-secours-%d-vram", port);
    return zone_ouvre(&zone, nom, octets, neuve);
}

void vram_libere(void) { zone_ferme(&zone); }

int vram_ecrit(uint64_t ou, const void *d, uint32_t n) {
    if (!zone.p || ou + n > zone.n) return -1;
    memcpy((uint8_t *)zone.p + ou, d, n);
    return 0;
}

int vram_lit(uint64_t ou, void *d, uint32_t n) {
    if (!zone.p || ou + n > zone.n) return -1;
    memcpy(d, (uint8_t *)zone.p + ou, n);
    return 0;
}
