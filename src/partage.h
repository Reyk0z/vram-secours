/* partage.h - memoire commune a deux programmes, verrouillee en RAM. */
#ifndef PARTAGE_H
#define PARTAGE_H
#include "plateforme.h"

typedef struct { void *p; uint64_t n; 
#ifdef _WIN32
    HANDLE h;
#endif
} zone_t;

/* neuve = 1 : cree ou remet a zero ; neuve = 0 : doit deja exister. */
static int zone_ouvre(zone_t *z, const char *nom, uint64_t n, int neuve) {
    char s[96];
    z->n = n;
#ifdef _WIN32
    snprintf(s, sizeof s, "Global\\%s", nom);
    z->h = neuve ? CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, (DWORD)(n >> 32), (DWORD)n, s)
                 : OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, s);
    if (!z->h) return -1;
    z->p = MapViewOfFile(z->h, FILE_MAP_ALL_ACCESS, 0, 0, (SIZE_T)n);
    if (!z->p || !VirtualLock(z->p, (SIZE_T)n)) {
        fprintf(stderr, "zone %s : erreur %lu\n", nom, GetLastError());
        if (z->p) UnmapViewOfFile(z->p);
        CloseHandle(z->h);
        z->p = NULL;
        return -1;
    }
#else
    int f;
    snprintf(s, sizeof s, "/dev/shm/%s", nom);
    if (neuve) unlink(s);
    f = open(s, O_RDWR | (neuve ? O_CREAT : 0), 0600);
    if (f < 0) return -1;
    if (neuve && ftruncate(f, (off_t)n)) { close(f); return -1; }
    z->p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
    close(f);
    if (z->p == MAP_FAILED) { z->p = NULL; return -1; }
#endif
    if (neuve) memset(z->p, 0, (size_t)n);
    return 0;
}

static void zone_ferme(zone_t *z) {
    if (!z->p) return;
#ifdef _WIN32
    UnmapViewOfFile(z->p);
    CloseHandle(z->h);
#else
    munmap(z->p, z->n);
#endif
    z->p = NULL;
}
#endif
