/* outils.c - petits outils de test pour Windows (machine jetable).
 *   outils memoire                       etat de la memoire et des pagefiles
 *   outils pagefile P:\pagefile.sys 1024 ajoute un pagefile (perdu au redemarrage)
 *   outils pression MO SECONDES          remplit la RAM et verifie chaque page en boucle
 *   outils attentes MO SECONDES          RAM pleine, acces au hasard : combien de temps on attend une page
 *   outils latence FICHIER NB            lectures de 4 Ko au hasard, sans cache Windows
 *   outils ecrire|verifier FICHIER MO    motif connu, sans cache Windows */
#include "plateforme.h"
#pragma comment(lib, "ntdll.lib")
#pragma comment(lib, "advapi32.lib")

typedef struct { USHORT Length, MaximumLength; PWSTR Buffer; } ustr_t;
typedef struct { ULONG Suivant, Total, Utilise, Pic; ustr_t Nom; } pf_t;
__declspec(dllimport) LONG NTAPI NtCreatePagingFile(ustr_t *, LARGE_INTEGER *, LARGE_INTEGER *, ULONG);
__declspec(dllimport) LONG NTAPI NtQuerySystemInformation(ULONG, void *, ULONG, ULONG *);

static uint64_t melange(uint64_t x) {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
static void remplit(uint64_t *p, uint64_t page, uint64_t tour) {
    int i;
    for (i = 0; i < 512; i++) p[i] = melange(page * 512 + i + (tour << 48));
}
static int juste(const uint64_t *p, uint64_t page, uint64_t tour) {
    int i;
    for (i = 0; i < 512; i++) if (p[i] != melange(page * 512 + i + (tour << 48))) return 0;
    return 1;
}

static void memoire(void) {
    static union { pf_t p; uint8_t b[8192]; } t;
    MEMORYSTATUSEX m;
    ULONG n = 0;
    LONG r;
    pf_t *p = &t.p;
    m.dwLength = sizeof m;
    GlobalMemoryStatusEx(&m);
    printf("  RAM libre %llu / %llu Mo ; memoire promise : reste %llu sur %llu Mo\n", m.ullAvailPhys >> 20, m.ullTotalPhys >> 20,
           m.ullAvailPageFile >> 20, m.ullTotalPageFile >> 20);
    r = NtQuerySystemInformation(18, &t, sizeof t, &n);
    if (r < 0) printf("  liste des pagefiles refusee : 0x%08lx\n", (unsigned long)r);
    else if (!n) printf("  aucun pagefile\n");
    else for (;;) {
        printf("  pagefile %.*S : %lu Mo, utilise %lu Mo, pic %lu Mo\n", p->Nom.Length / 2, p->Nom.Buffer, p->Total / 256, p->Utilise / 256, p->Pic / 256);
        if (!p->Suivant) break;
        p = (pf_t *)((uint8_t *)p + p->Suivant);
    }
    fflush(stdout);
}

static int ajoute(const wchar_t *f, int mo) {
    wchar_t nom[300];
    ustr_t u;
    LARGE_INTEGER t;
    TOKEN_PRIVILEGES p;
    HANDLE j;
    LONG r;
    OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &j);
    p.PrivilegeCount = 1;
    p.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    LookupPrivilegeValueW(NULL, L"SeCreatePagefilePrivilege", &p.Privileges[0].Luid);
    AdjustTokenPrivileges(j, FALSE, &p, 0, NULL, NULL);
    if (GetLastError()) { printf("privilege absent : %lu\n", GetLastError()); return 1; }
    swprintf(nom, 300, L"\\??\\%s", f);
    u.Buffer = nom; u.Length = (USHORT)(wcslen(nom) * 2); u.MaximumLength = u.Length + 2;
    t.QuadPart = (LONGLONG)mo << 20;
    r = NtCreatePagingFile(&u, &t, &t, 0);
    printf("NtCreatePagingFile : 0x%08lx %s\n", (unsigned long)r, r < 0 ? "REFUSE" : "ACCEPTE");
    return r < 0;
}

static int pression(int mo, int secondes) {
    uint64_t pages = (uint64_t)mo * 256, i, tour = 0, faux = 0;
    uint64_t *z = VirtualAlloc(NULL, (SIZE_T)mo << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    double t0 = maintenant_ms(), dernier = t0, plein;
    if (!z) { printf("ECHEC pression : memoire refusee (%lu)\n", GetLastError()); return 2; }
    for (i = 0; i < pages; i++) {
        remplit(z + i * 512, i, 0);
        if (maintenant_ms() - dernier > 5000) { dernier = maintenant_ms(); printf("[pression] rempli %llu / %d Mo\n", i / 256, mo); memoire(); }
    }
    printf("[pression] PLEIN %d Mo en %.0f s\n", mo, (maintenant_ms() - t0) / 1000);
    plein = maintenant_ms();
    memoire();
    while (maintenant_ms() - t0 < secondes * 1000.0 || !tour) {
        for (i = 0; i < pages; i++) {
            if (!juste(z + i * 512, i, tour)) faux++;
            remplit(z + i * 512, i, tour + 1);
            if (maintenant_ms() - dernier > 5000) { dernier = maintenant_ms(); printf("[pression] tour %llu, %llu Mo, pages fausses %llu, t=%.0f s\n", tour, i / 256, faux, (dernier - t0) / 1000); fflush(stdout); }
        }
        tour++;
    }
    printf("[pression] VITESSE %.0f Mo/s sur %llu tours, RAM pleine\n", tour * (double)mo / ((maintenant_ms() - plein) / 1000), tour);
    for (i = 0; i < pages; i++) if (!juste(z + i * 512, i, tour)) faux++;
    printf("[pression] FIN tours=%llu pages=%llu fausses=%llu %s\n", tour, pages, faux, faux ? "DONNEES FAUSSES" : "DONNEES EXACTES");
    return faux ? 1 : 0;
}

static int compare(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }

/* Le vrai ressenti : on touche des pages au hasard, et on chronometre celles que Windows doit aller chercher. */
static int attentes(int mo, int secondes) {
    enum { MAX = 400000 };
    uint64_t pages = (uint64_t)mo * 256, i, k, faux = 0, longues = 0;
    uint64_t *z = VirtualAlloc(NULL, (SIZE_T)mo << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint8_t *tour;
    double *d, t0, total = 0;
    SetProcessWorkingSetSize(GetCurrentProcess(), 64 << 20, (SIZE_T)-1 >> 20);
    tour = VirtualAlloc(NULL, (SIZE_T)pages, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    d = VirtualAlloc(NULL, MAX * sizeof *d, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!z || !tour || !d) { printf("ECHEC attentes : memoire refusee (%lu)\n", GetLastError()); return 2; }
    if (!VirtualLock(tour, (SIZE_T)pages) || !VirtualLock(d, MAX * sizeof *d)) printf("[attentes] verrouillage refuse (%lu)\n", GetLastError());
    for (i = 0; i < pages; i++) remplit(z + i * 512, i, 0);
    printf("[attentes] PLEIN\n");
    t0 = maintenant_ms();
    for (k = 0; maintenant_ms() - t0 < secondes * 1000.0; k++) {
        double a, b;
        i = melange(k * 2 + 1) % pages;
        a = maintenant_ms();
        (void)*(volatile uint64_t *)(z + i * 512);
        b = (maintenant_ms() - a) * 1000;
        if (b > 10) { if (longues < MAX) d[longues++] = b; total += b; }
        if (!juste(z + i * 512, i, tour[i])) faux++;
        if (k & 1) remplit(z + i * 512, i, ++tour[i]);
    }
    t0 = (maintenant_ms() - t0) / 1000;
    qsort(d, (size_t)longues, sizeof *d, compare);
    printf("[attentes] ACCES=%.0f par seconde, dont %.0f par seconde a aller chercher (%.1f %%)\n", k / t0, longues / t0, 100.0 * longues / k);
    if (longues) printf("[attentes] ATTENTE mediane=%.0f us ; 10 %% sous %.0f, 25 %% sous %.0f, 75 %% sous %.0f, 99 %% sous %.0f, pire %.0f us ; %.0f %% du temps a attendre\n",
                        d[longues / 2], d[longues / 10], d[longues / 4], d[longues * 3 / 4], d[longues * 99 / 100], d[longues - 1], total / 1e4 / t0);
    printf("[attentes] FIN fausses=%llu %s\n", faux, faux ? "DONNEES FAUSSES" : "DONNEES EXACTES");
    return faux ? 1 : 0;
}

static HANDLE ouvre(const wchar_t *f, int cree) {
    HANDLE h = CreateFileW(f, GENERIC_READ | GENERIC_WRITE, 0, NULL, cree ? CREATE_ALWAYS : OPEN_EXISTING, FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH, NULL);
    if (h == INVALID_HANDLE_VALUE) { printf("ouverture impossible : %lu\n", GetLastError()); exit(2); }
    return h;
}

static int latence(const wchar_t *f, int nb) {
    HANDLE h = ouvre(f, 0);
    LARGE_INTEGER t;
    void *b = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    double *d = malloc(sizeof *d * nb);
    int i;
    GetFileSizeEx(h, &t);
    for (i = 0; i < nb; i++) {
        OVERLAPPED o;
        DWORD n;
        uint64_t ou = melange(i + 12345) % (uint64_t)(t.QuadPart / 4096) * 4096;
        double a = maintenant_ms();
        memset(&o, 0, sizeof o); o.Offset = (DWORD)ou; o.OffsetHigh = (DWORD)(ou >> 32);
        if (!ReadFile(h, b, 4096, &n, &o)) { printf("lecture : erreur %lu\n", GetLastError()); return 2; }
        d[i] = (maintenant_ms() - a) * 1000;
    }
    qsort(d, nb, sizeof *d, compare);
    printf("lecture 4 Ko : mediane %.0f us, 99 %% sous %.0f us, pire %.0f us (%d lectures)\n", d[nb / 2], d[nb * 99 / 100], d[nb - 1], nb);
    return 0;
}

static int motif(const wchar_t *f, int mo, int ecrire) {
    HANDLE h = ouvre(f, ecrire);
    uint64_t *b = VirtualAlloc(NULL, 1 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE), faux = 0;
    double t0 = maintenant_ms();
    DWORD n;
    int i, j;
    for (i = 0; i < mo; i++) {
        if (ecrire) for (j = 0; j < 256; j++) remplit(b + j * 512, (uint64_t)i * 256 + j, 7);
        if (!(ecrire ? WriteFile(h, b, 1 << 20, &n, NULL) : ReadFile(h, b, 1 << 20, &n, NULL)) || n != 1 << 20) { printf("erreur %lu a %d Mo\n", GetLastError(), i); return 2; }
        if (!ecrire) for (j = 0; j < 256; j++) faux += !juste(b + j * 512, (uint64_t)i * 256 + j, 7);
    }
    printf("%s %d Mo en %.1f s", ecrire ? "ecrit" : "relu", mo, (maintenant_ms() - t0) / 1000);
    if (!ecrire) printf(", blocs faux : %llu", faux);
    printf("\n");
    return faux ? 1 : 0;
}

int wmain(int c, wchar_t **v) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (c == 2 && !wcscmp(v[1], L"memoire")) { memoire(); return 0; }
    if (c == 4 && !wcscmp(v[1], L"pagefile")) return ajoute(v[2], _wtoi(v[3]));
    if (c == 4 && !wcscmp(v[1], L"pression")) return pression(_wtoi(v[2]), _wtoi(v[3]));
    if (c == 4 && !wcscmp(v[1], L"attentes")) return attentes(_wtoi(v[2]), _wtoi(v[3]));
    if (c == 4 && !wcscmp(v[1], L"latence")) return latence(v[2], _wtoi(v[3]));
    if (c == 4 && !wcscmp(v[1], L"ecrire")) return motif(v[2], _wtoi(v[3]), 1);
    if (c == 4 && !wcscmp(v[1], L"verifier")) return motif(v[2], _wtoi(v[3]), 0);
    printf("commande inconnue\n");
    return 1;
}
