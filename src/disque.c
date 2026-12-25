/* disque.c - un disque dont les donnees sont en VRAM ET, juste apres, sur le SSD.
 *
 * Windows s'y connecte avec son propre client iSCSI (aucun pilote tiers).
 *   ecriture : VRAM + journal en RAM, reponse immediate ; copie sur le SSD en arriere-plan
 *   lecture  : VRAM ; sinon journal ; sinon SSD
 * Pourquoi ne pas attendre le SSD : NTFS peut avoir besoin d'une page rangee dans
 * NOTRE pagefile. Si on attendait NTFS pour repondre, tout Windows se figerait
 * (vu a l'etape A, essai 2).
 * Le journal et la VRAM sont partages avec un second programme, la "doublure",
 * qui reprend le disque si celui-ci meurt.
 *
 * Usage : disque --fichier F --taille-mo N --vram-mo M [--port 3260] [--doublure]
 * Commandes (port+1, 127.0.0.1) : etat | liberer | reprendre | arreter
 * Essai de la carte seule, sans disque ni pagefile : disque --essai-carte --vram-mo M
 * Prototype. */
#include "partage.h"
#include "vram.h"
#ifdef _WIN32
#include <psapi.h>
#endif

#define IQN "iqn.2026-12.local.vram-secours:disque0"
#define SECTEUR 512u
#define BLOC 4096u
#define MAX_TRANSFERT 262144u   /* 256 Ko par commande */
#define MAX_CONN 4
#define MAX_TACHES 32
#define VIDE 0xffffffffu
#ifndef JOURNAL
#define JOURNAL 16384u            /* blocs en attente de copie : 64 Mo */
#endif
#define COPIE 256u                /* blocs par ecriture SSD : 1 Mo */

/* ------------------------------------------------------------------ outils */
static uint32_t lit24(const uint8_t *p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }
static uint32_t lit32(const uint8_t *p) { return (uint32_t)p[0] << 24 | lit24(p + 1); }
static uint64_t lit64(const uint8_t *p) { return (uint64_t)lit32(p) << 32 | lit32(p + 4); }
static void met16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void met24(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 16); met16(p + 1, v); }
static void met32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); met24(p + 1, v); }
static void met64(uint8_t *p, uint64_t v) { met32(p, (uint32_t)(v >> 32)); met32(p + 4, (uint32_t)v); }

static void note(const char *quoi, long long n) {
    printf("[disque] %s", quoi);
    if (n >= 0) printf(" %lld", n);
    printf("\n");
    fflush(stdout);
}

static void *alloue_verrouille(size_t n) {
#ifdef _WIN32
    void *p = VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!p || !VirtualLock(p, n)) {
        fprintf(stderr, "memoire verrouillee impossible (%lu)\n", GetLastError());
        exit(2);
    }
#else
    void *p = NULL;
    if (posix_memalign(&p, 4096, n)) exit(2);
    memset(p, 0, n);
#endif
    return p;
}

/* Garde en RAM tout ce que ce programme a deja modifie (piles, tas, donnees du pilote graphique).
 * Si Windows rangeait une de ces pages dans NOTRE pagefile, il nous attendrait pour nous reveiller :
 * tout se fige (vu a l'etape B, essai 2). Le code, lui, se relit sur C: et ne craint rien. */
static uint64_t g_verrouille;
static void garde_en_ram(void) {
#ifdef _WIN32
    enum { LOT = 512 };
    static PSAPI_WORKING_SET_EX_INFORMATION w[LOT];
    MEMORY_BASIC_INFORMATION m;
    uint8_t *p = NULL;
    uint64_t total = 0, refus = 0;
    while (VirtualQuery(p, &m, sizeof m) == sizeof m) {
        uint8_t *b = m.BaseAddress;
        size_t pages = m.RegionSize / BLOC, i, j, k;
        DWORD droits = m.Protect & 0xff;
        int utile = m.State == MEM_COMMIT && !(m.Protect & PAGE_GUARD) && m.RegionSize <= ((SIZE_T)64 << 20) && m.Type != MEM_MAPPED &&
                    (droits == PAGE_READWRITE || droits == PAGE_WRITECOPY || droits == PAGE_EXECUTE_READWRITE || droits == PAGE_EXECUTE_WRITECOPY ||
                     (droits == PAGE_READONLY && m.Type == MEM_PRIVATE));
        for (i = 0; utile && i < pages; i += LOT) {
            size_t n = pages - i < LOT ? pages - i : LOT;
            for (j = 0; j < n; j++) w[j].VirtualAddress = b + (i + j) * BLOC;
            if (!K32QueryWorkingSetEx(GetCurrentProcess(), w, (DWORD)(n * sizeof *w))) break;
            for (j = 0; j < n; j = k) {
                for (k = j; k < n && w[k].VirtualAttributes.Valid; k++) { }
                if (k == j) { k++; continue; }
                if (VirtualLock(b + (i + j) * BLOC, (k - j) * BLOC)) total += k - j; else refus += k - j;
            }
        }
        p = b + m.RegionSize;
    }
    g_verrouille = total / 256;
    if (refus) printf("[disque] %llu Ko non verrouilles (%lu)\n", (unsigned long long)refus * 4, GetLastError());
#endif
}

/* ----------------------------------------------------------------- stockage */
#ifdef _WIN32
#define barriere() MemoryBarrier()
#else
#define barriere() __sync_synchronize()
#endif

/* Vu par les deux programmes. tete et queue ne font que monter. */
typedef struct {
    volatile uint64_t tete, queue;
    volatile uint32_t vram_ouverte;    /* 1 : la zone VRAM existe et sert */
    volatile uint32_t vram_numero;     /* change a chaque nouvelle zone */
    uint32_t bloc[JOURNAL];
} entete_t;

static fichier_t g_fichier;
static uint64_t g_taille, g_vram_octets;
static uint32_t g_places;               /* nombre de blocs que la VRAM peut tenir */
static zone_t g_z_journal, g_z_etiq;
static entete_t *g_j;
static uint8_t *g_jd;                   /* donnees du journal */
static volatile uint32_t *g_etiquette;  /* quel bloc du disque occupe chaque place */
static int g_vram_active;
static uint32_t g_vram_tenue;           /* numero de la zone que ce programme tient */
static verrou_t g_verrou;
static uint8_t *g_bord, *g_reprise;
static struct { uint64_t lectures, ecritures, blocs_vram, blocs_ssd, octets_lus, octets_ecrits, connexions, erreurs, attentes, journal_max, retards; double pire_lecture; } g_stat;
static int g_port = 3260;
static volatile int g_fin;

static int ssd_lit(uint64_t ou, void *d, uint32_t n) {
#ifdef _WIN32
    OVERLAPPED o; DWORD fait = 0;
    memset(&o, 0, sizeof o);
    o.Offset = (DWORD)ou; o.OffsetHigh = (DWORD)(ou >> 32);
    return ReadFile(g_fichier, d, n, &fait, &o) && fait == n ? 0 : -1;
#else
    return pread(g_fichier, d, n, (off_t)ou) == (ssize_t)n ? 0 : -1;
#endif
}

static int ssd_ecrit(uint64_t ou, const void *d, uint32_t n) {
#ifdef _WIN32
    OVERLAPPED o; DWORD fait = 0;
    memset(&o, 0, sizeof o);
    o.Offset = (DWORD)ou; o.OffsetHigh = (DWORD)(ou >> 32);
    return WriteFile(g_fichier, d, n, &fait, &o) && fait == n ? 0 : -1;
#else
    return pwrite(g_fichier, d, n, (off_t)ou) == (ssize_t)n ? 0 : -1;
#endif
}

/* ----- fonctions a appeler avec g_verrou ----- */
static void vram_abandonne(void) {
    g_vram_active = 0;
    g_j->vram_ouverte = 0;      /* la doublure lachera aussi la zone */
    vram_libere();
}

static void vram_active(void) {
    uint32_t i;
    for (i = 0; i < g_places; i++) g_etiquette[i] = VIDE;
    g_vram_tenue = ++g_j->vram_numero;
    barriere();
    g_j->vram_ouverte = 1;
    g_vram_active = 1;
}

/* Copie n blocs entre la VRAM et d, en un transfert par suite de places. */
static int vram_transfert(uint32_t bloc, uint8_t *d, uint32_t n, int ecrit) {
    while (n) {
        uint32_t p = bloc % g_places, m = g_places - p < n ? g_places - p : n;
        int r = ecrit ? vram_ecrit((uint64_t)p * BLOC, d, m * BLOC) : vram_lit((uint64_t)p * BLOC, d, m * BLOC);
        if (r < 0) { vram_abandonne(); return r; }
        if (r) { g_stat.retards++; return r; }
        bloc += m; d += (size_t)m * BLOC; n -= m;
    }
    return 0;
}

/* Une carte en retard n'arrete rien : le bloc reste "absent", le journal puis le SSD l'ont. */
static void vram_range(uint32_t bloc, const uint8_t *d, uint32_t n) {
    uint32_t i;
    if (!g_vram_active) return;
    for (i = 0; i < n; i++) g_etiquette[(bloc + i) % g_places] = VIDE;   /* mourir ici laisse un bloc absent, jamais un bloc faux */
    barriere();
    if (vram_transfert(bloc, (uint8_t *)d, n, 1)) return;
    barriere();
    for (i = 0; i < n; i++) g_etiquette[(bloc + i) % g_places] = bloc + i;
}

/* Lit n blocs entiers. */
static int blocs_lit(uint32_t bloc, uint8_t *d, uint32_t n) {
    uint32_t i;
    uint64_t q, k;
    int present = 0;
    if (g_vram_active) {
        for (i = 0; i < n; i++) if (g_etiquette[(bloc + i) % g_places] != bloc + i) break;
        present = i == n;
        if (present && !vram_transfert(bloc, d, n, 0)) { g_stat.blocs_vram += n; return 0; }
    }
    q = g_j->queue;             /* avant la lecture SSD : ce qui y arrive ensuite reste dans le journal */
    barriere();
    if (ssd_lit((uint64_t)bloc * BLOC, d, n * BLOC)) { g_stat.erreurs++; return -1; }
    for (k = q; k < g_j->tete; k++) {
        uint32_t b = g_j->bloc[k % JOURNAL];
        if (b - bloc < n) memcpy(d + (size_t)(b - bloc) * BLOC, g_jd + (size_t)(k % JOURNAL) * BLOC, BLOC);
    }
    g_stat.blocs_ssd += n;
    if (!present) vram_range(bloc, d, n);      /* present mais en retard : la VRAM a deja la bonne valeur */
    return 0;
}

/* 0 = fait, 1 = journal plein (a refaire plus tard), -1 = erreur */
static int disque_ecrit(uint64_t ou, const uint8_t *d, uint32_t n) {
    uint32_t b0 = (uint32_t)(ou / BLOC), b1 = (uint32_t)((ou + n - 1) / BLOC), nb = b1 - b0 + 1, i;
    uint32_t dans = (uint32_t)(ou % BLOC);
    uint64_t t, plein;
    int r = 1;
    verrou_prend(&g_verrou);
    t = g_j->tete;
    plein = t - g_j->queue;
    if (plein + nb <= JOURNAL) {
        const uint8_t *src = d;
        r = 0;
        if (dans || n % BLOC) {      /* bords partiels : completer avec le contenu actuel */
            if (blocs_lit(b0, g_bord, 1) || (nb > 1 && blocs_lit(b1, g_bord + (size_t)(nb - 1) * BLOC, 1))) r = -1;
            memcpy(g_bord + dans, d, n);
            src = g_bord;
        }
        if (!r) {
            for (i = 0; i < nb; i++) {
                memcpy(g_jd + (size_t)((t + i) % JOURNAL) * BLOC, src + (size_t)i * BLOC, BLOC);
                g_j->bloc[(t + i) % JOURNAL] = b0 + i;
            }
            barriere();
            /* La VRAM avant la publication : la doublure ne doit jamais relire un vieux bloc. */
            vram_range(b0, src, nb);
            barriere();
            g_j->tete = t + nb;
            if (plein + nb > g_stat.journal_max) g_stat.journal_max = plein + nb;
            g_stat.ecritures++;
            g_stat.octets_ecrits += n;
        }
    } else g_stat.attentes++;
    verrou_rend(&g_verrou);
    return r;
}

static int disque_lit(uint64_t ou, uint8_t *d, uint32_t n) {
    uint32_t b0 = (uint32_t)(ou / BLOC), nb = (uint32_t)((ou + n - 1) / BLOC) - b0 + 1, dans = (uint32_t)(ou % BLOC);
    double t0 = maintenant_ms();
    int r;
    verrou_prend(&g_verrou);
    if (dans || n % BLOC) {
        r = blocs_lit(b0, g_bord, nb);
        if (!r) memcpy(d, g_bord + dans, n);
    } else r = blocs_lit(b0, d, nb);
    g_stat.lectures++;
    g_stat.octets_lus += n;
    t0 = maintenant_ms() - t0;
    if (t0 > g_stat.pire_lecture) g_stat.pire_lecture = t0;
    verrou_rend(&g_verrou);
    return r;
}

static void termine_attentes(void);

/* SANS verrou pendant la reservation : elle peut durer, et Windows doit pouvoir
 * ranger des pages chez nous pour liberer la place demandee (essai 3 : fige). */
static int vram_demarre(void) {
    if (g_vram_active || !g_places) return 0;
    vram_rendue(5000);
    if (vram_reserve(g_vram_octets, g_port, 1, g_j->vram_numero + 1)) return -1;
    verrou_prend(&g_verrou);
    vram_active();
    verrou_rend(&g_verrou);
    return 0;
}

/* Copie le journal vers le SSD, dans l'ordre. Ne tient aucun verrou pendant l'ecriture. */
static THREAD_FN copieur(void *a) {
    (void)a;
    for (;;) {
        uint64_t q = g_j->queue, t = g_j->tete;
        uint32_t n = 1, b;
        barriere();
        if (q == t) { dors_ms(2); continue; }
        b = g_j->bloc[q % JOURNAL];
        while (n < COPIE && q + n < t && (q + n) % JOURNAL && g_j->bloc[(q + n) % JOURNAL] == b + n) n++;
        if (ssd_ecrit((uint64_t)b * BLOC, g_jd + (size_t)(q % JOURNAL) * BLOC, n * BLOC)) {
            verrou_prend(&g_verrou); g_stat.erreurs++; verrou_rend(&g_verrou);
            dors_ms(100);
            continue;
        }
        barriere();
        g_j->queue = q + n;
        termine_attentes();
    }
    THREAD_FIN;
}

/* Remplit la VRAM avec tout le disque, par petits morceaux, pour ne plus dependre du SSD en lecture. */
static THREAD_FN remplisseur(void *a) {
    uint32_t vu = 0, total = (uint32_t)(g_taille / BLOC);
    (void)a;
    for (;;) {
        uint32_t b;
        if (!g_vram_active || g_places < total || vu == g_vram_tenue) { dors_ms(100); continue; }
        vu = g_vram_tenue;
        for (b = 0; b < total && g_vram_active && vu == g_vram_tenue; b += 64) {
            uint32_t n = total - b < 64 ? total - b : 64, i;
            verrou_prend(&g_verrou);
            for (i = 0; i < n && g_vram_active; i++) if (g_etiquette[(b + i) % g_places] != b + i) break;
            if (i < n && g_vram_active) blocs_lit(b, g_reprise, n);
            verrou_rend(&g_verrou);
        }
        garde_en_ram();         /* le pilote graphique vient de beaucoup servir : ses pages utiles sont la */
        if (g_vram_active && vu == g_vram_tenue) { printf("[disque] VRAM complete, %llu Mo gardes en RAM\n", (unsigned long long)g_verrouille); fflush(stdout); }
    }
    THREAD_FIN;
}

/* ------------------------------------------------------------------- reseau */
static int recoit(sock_t s, void *d, uint32_t n) {
    uint8_t *p = d;
    while (n) {
        int r = recv(s, (char *)p, (int)n, 0);
        if (r > 0) { p += r; n -= (uint32_t)r; continue; }
        if (r == 0 || g_fin) return -1;
        /* Reveil toutes les 500 ms : evite que Windows range ce thread sur disque. */
#ifdef _WIN32
        if (WSAGetLastError() == WSAETIMEDOUT) continue;
#else
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
#endif
        return -1;
    }
    return 0;
}

static int envoie(sock_t s, const void *d, uint32_t n) {
    const uint8_t *p = d;
    while (n) {
#ifdef _WIN32
        int r = send(s, (const char *)p, (int)n, 0);
#else
        int r = (int)send(s, p, n, MSG_NOSIGNAL);
#endif
        if (r <= 0) return -1;
        p += r; n -= (uint32_t)r;
    }
    return 0;
}

static sock_t ecoute(int port) {
    struct sockaddr_in a;
    int un = 1;
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == SOCK_INVALIDE) return s;
#ifdef _WIN32
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&un, sizeof un);
#else
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &un, sizeof un);
#endif
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   /* jamais visible du reseau */
    if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 8)) { sock_ferme(s); return SOCK_INVALIDE; }
    return s;
}

static void regle_socket(sock_t s) {
    int un = 1, t = 1 << 20;
#ifdef _WIN32
    DWORD ms = 500;
#else
    struct timeval ms = { 0, 500000 };
#endif
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&un, sizeof un);
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char *)&t, sizeof t);
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char *)&t, sizeof t);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof ms);
}

/* -------------------------------------------------------------------- iSCSI */
typedef struct {
    int prise;               /* 1 : en reception ; 2 : complete, attend de la place au journal */
    uint32_t itt, attendu, recu, r2tsn, fin_salve;
    uint64_t ou;
    uint8_t *tampon;
} tache_t;

typedef struct {
    int prise;
    verrou_t v;         /* protege taches, numeros et envois : le copieur repond aussi */
    sock_t s;
    int decouverte, tsih;
    uint32_t statsn, expcmdsn, max_donnees, max_salve;
    tache_t tache[MAX_TACHES];
    uint8_t *pdu;       /* 48 octets d'en-tete + donnees, a envoyer */
    uint8_t *lu;        /* donnees recues hors ecritures, et lectures */
} conn_t;

static conn_t g_conn[MAX_CONN];

static uint32_t libres(conn_t *c) {
    uint32_t i, n = 0;
    for (i = 0; i < MAX_TACHES; i++) n += !c->tache[i].prise;
    return n;
}

static void met_sn(conn_t *c, uint8_t *h, int avance) {
    met32(h + 24, c->statsn);
    if (avance) c->statsn++;
    met32(h + 28, c->expcmdsn);
    met32(h + 32, c->expcmdsn + libres(c) - 1);
}

/* L'en-tete est dans c->pdu ; les donnees suivent. Un seul envoi = moins de latence. */
static int envoie_pdu(conn_t *c, uint32_t n) {
    uint32_t bourre = (4 - n % 4) % 4;
    met24(c->pdu + 5, n);
    memset(c->pdu + 48 + n, 0, bourre);
    return envoie(c->s, c->pdu, 48 + n + bourre);
}

static uint8_t *entete(conn_t *c, uint8_t op, uint32_t itt) {
    memset(c->pdu, 0, 48);
    c->pdu[0] = op;
    c->pdu[1] = 0x80;
    met32(c->pdu + 16, itt);
    return c->pdu;
}

static int repond(conn_t *c, uint32_t itt, uint8_t statut, uint32_t sens, uint32_t demande, uint32_t fait) {
    uint8_t *h = entete(c, 0x21, itt);
    uint32_t n = 0;
    h[3] = statut;
    met_sn(c, h, 1);
    if (fait < demande) { h[1] |= 0x02; met32(h + 44, demande - fait); }
    if (statut == 2) {   /* CHECK CONDITION : sens = cle, asc, ascq */
        uint8_t *d = h + 48;
        memset(d, 0, 20);
        met16(d, 18);
        d[2] = 0x70; d[4] = (uint8_t)(sens >> 16); d[9] = 10;
        d[14] = (uint8_t)(sens >> 8); d[15] = (uint8_t)sens;
        n = 20;
    }
    return envoie_pdu(c, n);
}

static int envoie_donnees(conn_t *c, uint32_t itt, const uint8_t *d, uint32_t n, uint32_t demande) {
    uint32_t ou = 0, sn = 0;
    if (n > demande) n = demande;
    if (!n) return repond(c, itt, 0, 0, demande, 0);
    while (ou < n) {
        uint32_t m = n - ou < c->max_donnees ? n - ou : c->max_donnees;
        int fin = ou + m == n;
        uint8_t *h = entete(c, 0x25, itt);
        h[1] = 0;
        met32(h + 20, VIDE);
        met_sn(c, h, fin);
        if (fin) {
            h[1] = 0x81;                 /* fin + statut GOOD dans la meme trame */
            if (n < demande) { h[1] |= 0x02; met32(h + 44, demande - n); }
        } else met32(h + 24, 0);
        met32(h + 36, sn++);
        met32(h + 40, ou);
        memcpy(h + 48, d + ou, m);
        if (envoie_pdu(c, m)) return -1;
        ou += m;
    }
    return 0;
}

static int demande_suite(conn_t *c, tache_t *t) {
    uint32_t m = t->attendu - t->recu;
    uint8_t *h = entete(c, 0x31, t->itt);
    if (m > c->max_salve) m = c->max_salve;
    met32(h + 20, (uint32_t)(t - c->tache));
    met_sn(c, h, 0);
    met32(h + 36, t->r2tsn++);
    met32(h + 40, t->recu);
    met32(h + 44, m);
    t->fin_salve = t->recu + m;
    return envoie_pdu(c, 0);
}

static int finit_ecriture(conn_t *c, tache_t *t) {
    int r = disque_ecrit(t->ou, t->tampon, t->attendu);
    if (r == 1) { t->prise = 2; return 0; }
    t->prise = 0;
    return r ? repond(c, t->itt, 2, 0x030c00, t->attendu, 0) : repond(c, t->itt, 0, 0, t->attendu, t->attendu);
}

/* Appele par le copieur quand de la place s'est liberee. */
static void termine_attentes(void) {
    int i, j;
    for (i = 0; i < MAX_CONN; i++) {
        conn_t *c = &g_conn[i];
        verrou_prend(&c->v);
        for (j = 0; j < MAX_TACHES; j++)
            if (c->tache[j].prise == 2) {
                finit_ecriture(c, &c->tache[j]);
                if (c->tache[j].prise == 2) break;      /* toujours plein */
            }
        verrou_rend(&c->v);
    }
}

static uint32_t inquiry(const uint8_t *cdb, uint8_t *d, int lun0) {
    static const char serie[] = "VRAMSECOURS0001";
    memset(d, 0, 256);
    if (!lun0) { d[0] = 0x7f; d[4] = 31; return 36; }
    if (!(cdb[1] & 1)) {
        d[2] = 5; d[3] = 2; d[4] = 31; d[7] = 2;
        memcpy(d + 8, "VRAMSEC DISQUE SECOURS  A001", 28);
        return 36;
    }
    d[1] = cdb[2];
    switch (cdb[2]) {
    case 0x00: d[3] = 5; d[4] = 0; d[5] = 0x80; d[6] = 0x83; d[7] = 0xb0; d[8] = 0xb1; return 9;
    case 0x80: d[3] = 15; memcpy(d + 4, serie, 15); return 19;
    case 0x83:
        d[3] = 12;
        d[4] = 1; d[5] = 3; d[7] = 8;            /* identifiant NAA local, stable : meme disque apres reprise */
        met64(d + 8, 0x3000565241533031ull);
        return 16;
    case 0xb0: d[3] = 0x3c; met16(d + 6, 8); met32(d + 8, MAX_TRANSFERT / SECTEUR); met32(d + 12, 65536 / SECTEUR); return 64;
    case 0xb1: d[3] = 0x3c; met16(d + 4, 1); return 64;   /* non rotatif */
    }
    return 0;
}

static int commande(conn_t *c, const uint8_t *h, const uint8_t *imm, uint32_t nimm) {
    const uint8_t *cdb = h + 32;
    uint8_t *d = c->lu;
    uint32_t itt = lit32(h + 16), edtl = lit32(h + 20), n = 0, secteurs = 0;
    uint64_t lba = 0, total = g_taille / SECTEUR;
    int lun0 = lit64(h + 8) == 0;

    if (cdb[0] == 0x12) {
        n = inquiry(cdb, d, lun0);
        if (!n) return repond(c, itt, 2, 0x052400, edtl, 0);
        if (n > (uint32_t)(cdb[3] << 8 | cdb[4])) n = (uint32_t)(cdb[3] << 8 | cdb[4]);
        return envoie_donnees(c, itt, d, n, edtl);
    }
    if (cdb[0] == 0xa0) {
        memset(d, 0, 16); d[3] = 8; n = 16;
        if (n > lit32(cdb + 6)) n = lit32(cdb + 6);
        return envoie_donnees(c, itt, d, n, edtl);
    }
    if (!lun0) return repond(c, itt, 2, 0x052500, edtl, 0);

    switch (cdb[0]) {
    case 0x00: case 0x1b: case 0x35: case 0x91: case 0x2f: case 0x8f: case 0x1e:
        return repond(c, itt, 0, 0, edtl, 0);     /* contenu perdu au redemarrage de toute facon */
    case 0x25:
        met32(d, total - 1 > 0xffffffffu ? 0xffffffffu : (uint32_t)(total - 1)); met32(d + 4, SECTEUR);
        return envoie_donnees(c, itt, d, 8, edtl);
    case 0x9e:
        if ((cdb[1] & 0x1f) != 0x10) break;
        memset(d, 0, 32); met64(d, total - 1); met32(d + 8, SECTEUR); d[13] = 3;
        n = 32; if (n > lit32(cdb + 10)) n = lit32(cdb + 10);
        return envoie_donnees(c, itt, d, n, edtl);
    case 0x1a: case 0x5a: {
        int dix = cdb[0] == 0x5a, page = cdb[2] & 0x3f;
        uint32_t e = dix ? 8 : 4, max = dix ? (uint32_t)(cdb[7] << 8 | cdb[8]) : cdb[4];
        memset(d, 0, 64); n = e;
        if (page == 0x08 || page == 0x3f) { d[n] = 0x08; d[n + 1] = 18; n += 20; }   /* pas de cache d'ecriture */
        if (dix) { met16(d, n - 2); d[3] = 0x10; } else { d[0] = (uint8_t)(n - 1); d[2] = 0x10; }
        return envoie_donnees(c, itt, d, n < max ? n : max, edtl);
    }
    case 0x03:
        memset(d, 0, 18); d[0] = 0x70; d[7] = 10;
        return envoie_donnees(c, itt, d, 18, edtl);
    case 0x08: case 0x0a: lba = lit24(cdb + 1) & 0x1fffff; secteurs = cdb[4] ? cdb[4] : 256; goto transfert;
    case 0x28: case 0x2a: lba = lit32(cdb + 2); secteurs = (uint32_t)(cdb[7] << 8 | cdb[8]); goto transfert;
    case 0xa8: case 0xaa: lba = lit32(cdb + 2); secteurs = lit32(cdb + 6); goto transfert;
    case 0x88: case 0x8a: lba = lit64(cdb + 2); secteurs = lit32(cdb + 10); goto transfert;
    }
    return repond(c, itt, 2, 0x052000, edtl, 0);

transfert:
    if (secteurs > MAX_TRANSFERT / SECTEUR) return repond(c, itt, 2, 0x052400, edtl, 0);
    if (lba > total || secteurs > total - lba) return repond(c, itt, 2, 0x052100, edtl, 0);
    n = secteurs * SECTEUR;
    if (!n) return repond(c, itt, 0, 0, edtl, 0);
    if (!(cdb[0] & 0x02)) {      /* lecture : 08 28 a8 88 */
        if (disque_lit(lba * SECTEUR, d, n)) return repond(c, itt, 2, 0x031100, edtl, 0);
        return envoie_donnees(c, itt, d, n, edtl);
    } else {
        uint32_t i;
        tache_t *t = NULL;
        if (edtl != n || nimm > n) return repond(c, itt, 2, 0x052400, edtl, 0);
        for (i = 0; i < MAX_TACHES; i++) if (!c->tache[i].prise) { t = &c->tache[i]; break; }
        if (!t) return repond(c, itt, 0x28, 0, edtl, 0);   /* TASK SET FULL */
        t->prise = 1; t->itt = itt; t->attendu = n; t->recu = nimm; t->r2tsn = 0; t->ou = lba * SECTEUR;
        memcpy(t->tampon, imm, nimm);
        return t->recu == t->attendu ? finit_ecriture(c, t) : demande_suite(c, t);
    }
}

static int cle_egale(const char *k, const char *nom, size_t n) { return strlen(nom) == n && !memcmp(k, nom, n); }

static uint32_t ajoute_cle(char *r, uint32_t n, const char *k, size_t nk, const char *v) {
    size_t nv = strlen(v);
    if (n + nk + nv + 2 > 8000) return n;
    memcpy(r + n, k, nk); r[n + nk] = '='; memcpy(r + n + nk + 1, v, nv + 1);
    return n + (uint32_t)(nk + nv + 2);
}

/* Reponses aux parametres proposes par Windows. */
static uint32_t negocie(conn_t *c, const char *q, uint32_t nq, char *r) {
    uint32_t i = 0, n = 0;
    while (i < nq) {
        const char *k = q + i, *v = memchr(k, '=', nq - i);
        size_t l = strnlen(k, nq - i), nk;
        char b[32];
        if (!v || (size_t)(v - k) >= l) { i += (uint32_t)l + 1; continue; }
        nk = (size_t)(v++ - k);
#define CLE(x) cle_egale(k, x, nk)
        if (CLE("InitiatorName") || CLE("InitiatorAlias") || CLE("TargetName") || CLE("TargetAlias")) { }
        else if (CLE("SessionType")) c->decouverte = !strncmp(v, "Discovery", 9);
        else if (CLE("AuthMethod") || CLE("HeaderDigest") || CLE("DataDigest")) n = ajoute_cle(r, n, k, nk, "None");
        else if (CLE("MaxRecvDataSegmentLength")) {
            uint32_t m = (uint32_t)atoi(v);
            c->max_donnees = m < 512 ? 512 : m > MAX_TRANSFERT ? MAX_TRANSFERT : m & ~511u;
            n = ajoute_cle(r, n, k, nk, "262144");
        } else if (CLE("MaxBurstLength") || CLE("FirstBurstLength")) {
            uint32_t m = (uint32_t)atoi(v), max = k[0] == 'M' ? MAX_TRANSFERT : 65536;
            if (m > max) m = max;
            if (m < 512) m = 512;
            if (k[0] == 'M') c->max_salve = m & ~511u;
            snprintf(b, sizeof b, "%u", m);
            n = ajoute_cle(r, n, k, nk, b);
        } else if (CLE("InitialR2T") || CLE("DataPDUInOrder") || CLE("DataSequenceInOrder")) n = ajoute_cle(r, n, k, nk, "Yes");
        else if (CLE("ImmediateData")) n = ajoute_cle(r, n, k, nk, !strncmp(v, "Yes", 3) ? "Yes" : "No");
        else if (CLE("MaxConnections") || CLE("MaxOutstandingR2T")) n = ajoute_cle(r, n, k, nk, "1");
        else if (CLE("ErrorRecoveryLevel") || CLE("DefaultTime2Retain")) n = ajoute_cle(r, n, k, nk, "0");
        else if (CLE("DefaultTime2Wait")) { snprintf(b, sizeof b, "%d", atoi(v)); n = ajoute_cle(r, n, k, nk, b); }
        else if (CLE("OFMarker") || CLE("IFMarker")) n = ajoute_cle(r, n, k, nk, "No");
        else if (CLE("SendTargets")) {
            char adr[64];
            snprintf(adr, sizeof adr, "127.0.0.1:%d,1", g_port);
            n = ajoute_cle(r, n, "TargetName", 10, IQN);
            n = ajoute_cle(r, n, "TargetAddress", 13, adr);
        } else n = ajoute_cle(r, n, k, nk, "NotUnderstood");
#undef CLE
        i += (uint32_t)l + 1;
    }
    return n;
}

/* Traite les messages d'une connexion jusqu'a sa fin. */
static int traite(conn_t *c, uint8_t *h, uint8_t *d, uint32_t n, int *connecte, int *premier);

static void sert(conn_t *c) {
    uint8_t h[48], *ahs = c->lu, *d = c->lu + 1024;
    int connecte = 0, premier = 1;
    c->statsn = 1; c->max_donnees = 8192; c->max_salve = MAX_TRANSFERT; c->decouverte = 0;

    while (!g_fin && !recoit(c->s, h, 48)) {
        uint32_t n = lit24(h + 5), bourre = (4 - n % 4) % 4, itt = lit32(h + 16);
        uint8_t op = h[0] & 0x3f;
        int fin;
        if (n > MAX_TRANSFERT || (h[4] && recoit(c->s, ahs, h[4] * 4u))) return;

        if (op == 0x05) {        /* suite d'une ecriture, recue droit dans son tampon */
            uint32_t i = lit32(h + 20), ou = lit32(h + 40);
            uint8_t jette[4];
            tache_t *t = i < MAX_TACHES ? &c->tache[i] : NULL;
            if (!connecte || !t || t->prise != 1 || t->itt != itt || ou != t->recu || n > t->fin_salve - t->recu) return;
            if (recoit(c->s, t->tampon + ou, n) || recoit(c->s, jette, bourre)) return;
            t->recu += n;
            if (h[1] & 0x80) {
                if (t->recu != t->fin_salve) return;
                verrou_prend(&c->v);
                fin = t->recu == t->attendu ? finit_ecriture(c, t) : demande_suite(c, t);
                verrou_rend(&c->v);
                if (fin) return;
            }
            continue;
        }
        if (recoit(c->s, d, n + bourre)) return;
        verrou_prend(&c->v);
        fin = traite(c, h, d, n, &connecte, &premier);
        verrou_rend(&c->v);
        if (fin) return;
    }
}

/* 0 = continuer, 1 = fermer la connexion. Appeler avec c->v. */
static int traite(conn_t *c, uint8_t *h, uint8_t *d, uint32_t n, int *connecte, int *premier) {
    uint32_t itt = lit32(h + 16), r;
    uint8_t op = h[0] & 0x3f, *rep;
    if (!*connecte && op != 0x03) return 1;
    if (*connecte && !(h[0] & 0x40) && op != 0x10) c->expcmdsn = lit32(h + 24) + 1;

    switch (op) {
    case 0x03:               /* connexion */
        if (*premier) { c->expcmdsn = lit32(h + 24); *premier = 0; }
        rep = entete(c, 0x23, itt);
        rep[1] = h[1] & 0x8f;
        memcpy(rep + 8, h + 8, 6);
        if (h[14] || h[15]) {          /* session d'avant une reprise : Windows en ouvrira une neuve */
            rep[1] = 0; rep[36] = 2; rep[37] = 0x0a;
            met_sn(c, rep, 1);
            envoie_pdu(c, 0);
            return 1;
        }
        r = negocie(c, (char *)d, n, (char *)rep + 48);
        if (c->statsn == 1 && !c->decouverte) r = ajoute_cle((char *)rep + 48, r, "TargetPortalGroupTag", 20, "1");
        met_sn(c, rep, 1);
        if ((h[1] & 0x80) && (h[1] & 3) == 3) { *connecte = 1; met16(rep + 14, (uint32_t)c->tsih); }
        if (envoie_pdu(c, r)) return 1;
        if (*connecte && !c->decouverte) note("Windows est connecte au disque, session", c->tsih);
        break;
    case 0x01: if (commande(c, h, d, n)) return 1; break;
    case 0x00:
        if (itt == VIDE) break;
        rep = entete(c, 0x20, itt);
        met32(rep + 20, VIDE);
        met_sn(c, rep, 1);
        memcpy(rep + 48, d, n);
        if (envoie_pdu(c, n)) return 1;
        break;
    case 0x02:               /* annulation / remise a zero : rien n'est en attente cote SSD */
        if ((h[1] & 0x7f) == 5 || (h[1] & 0x7f) == 6 || (h[1] & 0x7f) == 2)
            for (r = 0; r < MAX_TACHES; r++) c->tache[r].prise = 0;
        else
            for (r = 0; r < MAX_TACHES; r++) if (c->tache[r].prise && c->tache[r].itt == lit32(h + 20)) c->tache[r].prise = 0;
        rep = entete(c, 0x22, itt);
        met_sn(c, rep, 1);
        if (envoie_pdu(c, 0)) return 1;
        break;
    case 0x04:
        rep = entete(c, 0x24, itt);
        met32(rep + 20, VIDE);
        r = negocie(c, (char *)d, n, (char *)rep + 48);
        met_sn(c, rep, 1);
        if (envoie_pdu(c, r)) return 1;
        break;
    case 0x06:
        rep = entete(c, 0x26, itt);
        met_sn(c, rep, 1);
        envoie_pdu(c, 0);
        if (!c->decouverte) note("Windows s'est deconnecte proprement", -1);
        return 1;
    default:
        rep = entete(c, 0x3f, VIDE);
        rep[2] = 5;
        met_sn(c, rep, 1);
        memcpy(rep + 48, h, 48);
        if (envoie_pdu(c, 48)) return 1;
    }
    return 0;
}

static THREAD_FN connexion(void *a) {
    conn_t *c = a;
    int i;
    sert(c);
    verrou_prend(&c->v);
    for (i = 0; i < MAX_TACHES; i++) c->tache[i].prise = 0;
    sock_ferme(c->s);
    verrou_rend(&c->v);
    verrou_prend(&g_verrou);
    c->prise = 0;
    verrou_rend(&g_verrou);
    THREAD_FIN;
}

/* --------------------------------------------------------------- commandes */
static THREAD_FN commandes(void *a) {
    sock_t l;
    (void)a;
    while ((l = ecoute(g_port + 1)) == SOCK_INVALIDE) dors_ms(50);
    for (;;) {
        char q[32], r[1024];
        int n;
        double t0;
        sock_t s = accept(l, NULL, NULL);
        if (s == SOCK_INVALIDE) continue;
        regle_socket(s);
        n = recv(s, q, sizeof q - 1, 0);
        q[n > 0 ? n : 0] = 0;
        r[0] = 0;
        t0 = maintenant_ms();
        if (!strncmp(q, "reprendre", 9)) {
            int echec = vram_demarre();
            if (echec) snprintf(r, sizeof r, "ECHEC : VRAM non disponible\n");
            else snprintf(r, sizeof r, "VRAM reprise en %.0f ms\n", maintenant_ms() - t0);
        }
        verrou_prend(&g_verrou);
        if (r[0]) { }
        else if (!strncmp(q, "liberer", 7)) {
            int fini;
            vram_abandonne();
            verrou_rend(&g_verrou);         /* Windows continue pendant que la carte se vide */
            fini = vram_rendue(30000);
            snprintf(r, sizeof r, fini ? "VRAM liberee en %.1f ms\n" : "VRAM pas encore rendue apres %.0f ms\n", maintenant_ms() - t0);
            verrou_prend(&g_verrou);
        } else if (!strncmp(q, "arreter", 7)) {
            g_fin = 1;
            snprintf(r, sizeof r, "arret\n");
        } else {
            snprintf(r, sizeof r,
                "vram=%s active=%d lectures=%llu ecritures=%llu blocs_depuis_vram=%llu blocs_depuis_ssd=%llu mo_lus=%llu mo_ecrits=%llu connexions=%llu erreurs=%llu en_attente_ssd=%llu journal_max=%llu journal_plein=%llu retards_carte=%llu pire_lecture_ms=%.1f garde_en_ram_mo=%llu\n",
                vram_nom(), g_vram_active, (unsigned long long)g_stat.lectures, (unsigned long long)g_stat.ecritures,
                (unsigned long long)g_stat.blocs_vram, (unsigned long long)g_stat.blocs_ssd,
                (unsigned long long)(g_stat.octets_lus >> 20), (unsigned long long)(g_stat.octets_ecrits >> 20),
                (unsigned long long)g_stat.connexions, (unsigned long long)g_stat.erreurs,
                (unsigned long long)(g_j->tete - g_j->queue), (unsigned long long)g_stat.journal_max, (unsigned long long)g_stat.attentes, (unsigned long long)g_stat.retards, g_stat.pire_lecture, (unsigned long long)g_verrouille);
        }
        verrou_rend(&g_verrou);
        envoie(s, r, (uint32_t)strlen(r));
        sock_ferme(s);
        if (g_fin) { dors_ms(200); exit(0); }
    }
    THREAD_FIN;
}

/* --------------------------------------------------------------- demarrage */
static int ouvre_fichier(const char *f, int existe) {
#ifdef _WIN32
    LARGE_INTEGER t;
    g_fichier = CreateFileA(f, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            existe ? OPEN_EXISTING : OPEN_ALWAYS, FILE_FLAG_NO_BUFFERING, NULL);
    if (g_fichier == INVALID_HANDLE_VALUE) return -1;
    {   /* NTFS ne note plus les dates a chaque ecriture : moins de travail cache. */
        FILETIME jamais = { 0xffffffff, 0xffffffff };
        SetFileTime(g_fichier, NULL, &jamais, &jamais);
    }
    if (!GetFileSizeEx(g_fichier, &t)) return -1;
    if ((uint64_t)t.QuadPart == g_taille) return 0;
#else
    g_fichier = open(f, O_RDWR | (existe ? 0 : O_CREAT), 0600);
    if (g_fichier < 0) return -1;
    if ((uint64_t)lseek(g_fichier, 0, SEEK_END) == g_taille) return 0;
#endif
    if (existe) return -1;
    {   /* Ecrit tout le fichier d'avance : plus aucune place a trouver ensuite. */
        uint64_t o;
        uint8_t *z = alloue_verrouille(MAX_TRANSFERT);
        note("preparation du fichier sur le SSD, Mo :", (long long)(g_taille >> 20));
        for (o = 0; o < g_taille; o += MAX_TRANSFERT) if (ssd_ecrit(o, z, MAX_TRANSFERT)) return -1;   /* taille en Mo entiers */
    }
    return 0;
}

/* Journal et etiquettes, partages avec la doublure. */
static int zones(int neuve) {
    char a[64], b[64];
    snprintf(a, sizeof a, "vram-secours-%d-journal", g_port);
    snprintf(b, sizeof b, "vram-secours-%d-etiquettes", g_port);
    if (zone_ouvre(&g_z_journal, a, ((sizeof(entete_t) + BLOC - 1) / BLOC + JOURNAL) * (uint64_t)BLOC, neuve) ||
        zone_ouvre(&g_z_etiq, b, ((uint64_t)g_places * 4 + BLOC) / BLOC * BLOC, neuve)) return -1;
    g_j = g_z_journal.p;
    g_jd = (uint8_t *)g_z_journal.p + (sizeof(entete_t) + BLOC - 1) / BLOC * BLOC;
    g_etiquette = g_z_etiq.p;
    return 0;
}

/* La doublure tient la meme VRAM que le principal, et la lache en meme temps que lui. */
static void suit_vram(void) {
    if (g_vram_tenue && (!g_j->vram_ouverte || g_vram_tenue != g_j->vram_numero)) { vram_libere(); g_vram_tenue = 0; }
    if (!g_vram_tenue && g_j->vram_ouverte) {
        uint32_t n = g_j->vram_numero;
        if (!vram_reserve(g_vram_octets, g_port, 0, n)) {
            uint32_t i;
            g_vram_tenue = n;
            for (i = 0; i < 200; i++) vram_lit((uint64_t)(i % (g_places < 64 ? 1 : g_places / 64)) * 64 * BLOC, g_reprise, BLOC);   /* s'echauffe */
        }
        garde_en_ram();
    }
}

/* ------------------------------------------------- essai de la carte seule */
static int croissant(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }

static void dit_memoire(const char *quand) {
#ifdef _WIN32
    MEMORYSTATUSEX m;
    m.dwLength = sizeof m;
    GlobalMemoryStatusEx(&m);
    printf("[carte] %s : RAM libre %llu Mo, memoire promise restante %llu Mo\n", quand, m.ullAvailPhys >> 20, m.ullAvailPageFile >> 20);
#else
    printf("[carte] %s\n", quand);
#endif
    fflush(stdout);
}

static uint64_t hasard(uint64_t x) {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static int essai_carte(void) {
    enum { GROS = 65536 * 4, NB = 5000 };
    static double t[NB];
    uint64_t *b = alloue_verrouille(GROS), o, k, faux = 0, tard = 0;
    double t0;
    int i, passe;
    dit_memoire("avant");
    t0 = maintenant_ms();
    if (vram_reserve(g_vram_octets, g_port, 1, 1)) { printf("[carte] ECHEC : VRAM refusee\n"); return 2; }
    printf("[carte] %s : %llu Mo reserves en %.0f ms\n", vram_nom(), (unsigned long long)(g_vram_octets >> 20), maintenant_ms() - t0);
    dit_memoire("VRAM prise ");
    for (passe = 0; passe < 2; passe++) {
        t0 = maintenant_ms();
        for (o = 0; o + GROS <= g_vram_octets; o += GROS) {
            int r;
            if (!passe) for (k = 0; k < GROS / 8; k++) b[k] = hasard(o + k * 8);
            r = passe ? vram_lit(o, b, GROS) : vram_ecrit(o, b, GROS);
            if (r < 0) { printf("[carte] ECHEC a %llu Mo\n", (unsigned long long)(o >> 20)); return 2; }
            if (r) { tard++; dors_ms(200); o -= GROS; continue; }
            if (passe) for (k = 0; k < GROS / 8; k++) if (b[k] != hasard(o + k * 8)) { faux++; break; }
        }
        printf("[carte] %s de toute la VRAM en %.2f s\n", passe ? "relecture et controle" : "ecriture", (maintenant_ms() - t0) / 1000);
    }
    dit_memoire("VRAM remplie");
    for (passe = 0; passe < 4; passe++) {
        uint32_t n = passe < 2 ? BLOC : GROS;
        for (i = 0; i < NB; i++) {
            o = hasard((uint64_t)i + 77) % (g_vram_octets / n) * n;
            t0 = maintenant_ms();
            if (passe & 1 ? vram_ecrit(o, b, n) : vram_lit(o, b, n)) tard++;
            t[i] = (maintenant_ms() - t0) * 1000;
        }
        qsort(t, NB, sizeof *t, croissant);
        printf("[carte] %s de %3u Ko au hasard : mediane %.0f us, 99 %% sous %.0f us, pire %.0f us, soit %.1f Go/s\n", passe & 1 ? "ecriture" : "lecture ",
               n / 1024, t[NB / 2], t[NB * 99 / 100], t[NB - 1], n / t[NB / 2] / 1000);
    }
    t0 = maintenant_ms();
    vram_libere();
    vram_rendue(30000);
    printf("[carte] VRAM rendue en %.0f ms\n", maintenant_ms() - t0);
    dit_memoire("apres");
    printf("[carte] morceaux faux : %llu, retards : %llu : %s\n", (unsigned long long)faux, (unsigned long long)tard, faux ? "DONNEES FAUSSES" : "DONNEES EXACTES");
    return faux ? 1 : 0;
}

int main(int argc, char **argv) {
    const char *fichier = NULL;
    int i, j, doublure = 0, essai = 0, carte = 0;
    sock_t l;
    for (i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : "";
        if (!strcmp(argv[i], "--fichier")) { fichier = v; i++; }
        else if (!strcmp(argv[i], "--taille-mo")) { g_taille = (uint64_t)atoi(v) << 20; i++; }
        else if (!strcmp(argv[i], "--vram-mo")) { g_vram_octets = (uint64_t)atoi(v) << 20; i++; }
        else if (!strcmp(argv[i], "--port")) { g_port = atoi(v); i++; }
        else if (!strcmp(argv[i], "--doublure")) doublure = 1;
        else if (!strcmp(argv[i], "--essai-carte")) essai = 1;
        else if (!strcmp(argv[i], "--carte")) { carte = atoi(v); i++; }      /* lance par le programme lui-meme */
        else { fprintf(stderr, "option inconnue : %s\n", argv[i]); return 1; }
    }
    if (carte) return vram_ouvrier(g_vram_octets, g_port, (uint32_t)carte);
    if (essai && !g_vram_octets) g_vram_octets = 1024ull << 20;
    if (!essai && (!fichier || !g_taille)) { fprintf(stderr, "usage : disque --fichier F --taille-mo N --vram-mo M [--port P] [--doublure]\n"); return 1; }
    g_places = (uint32_t)(g_vram_octets / BLOC);
    verrou_init(&g_verrou);

#ifdef _WIN32
    {
        WSADATA w;
        SIZE_T min = (SIZE_T)vram_ram(g_vram_octets) + ((SIZE_T)JOURNAL * BLOC) + ((SIZE_T)128 << 20);
        WSAStartup(MAKEWORD(2, 2), &w);
        /* Interdit a Windows de mettre CE programme dans le pagefile (risque de blocage). */
        if (!SetProcessWorkingSetSizeEx(GetCurrentProcess(), min, min + ((SIZE_T)256 << 20), QUOTA_LIMITS_HARDWS_MIN_ENABLE | QUOTA_LIMITS_HARDWS_MAX_DISABLE))
            { fprintf(stderr, "reservation de RAM refusee (%lu)\n", GetLastError()); return 2; }
        SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    }
#else
    signal(SIGPIPE, SIG_IGN);
    mlockall(MCL_CURRENT);
#endif

    if (essai) return essai_carte();

    /* Tout est reserve maintenant : aucune allocation pendant le service. */
    for (i = 0; i < MAX_CONN; i++) {
        uint8_t *t = alloue_verrouille((size_t)MAX_TACHES * MAX_TRANSFERT);
        for (j = 0; j < MAX_TACHES; j++) g_conn[i].tache[j].tampon = t + (size_t)j * MAX_TRANSFERT;
        g_conn[i].pdu = alloue_verrouille(MAX_TRANSFERT + 4096);
        g_conn[i].lu = alloue_verrouille(MAX_TRANSFERT + 4096);
        g_conn[i].tsih = i + 1;
        verrou_init(&g_conn[i].v);
    }
    g_bord = alloue_verrouille(MAX_TRANSFERT + 2 * BLOC);
    g_reprise = alloue_verrouille(64 * BLOC);
    if (ouvre_fichier(fichier, doublure)) { fprintf(stderr, "fichier SSD inutilisable : %s\n", fichier); return 2; }

    /* Un seul programme sert le disque ; l'autre attend ici, deja pret. */
    {
#ifdef _WIN32
        char nom[64];
        HANDLE m;
        snprintf(nom, sizeof nom, "Global\\vram-secours-%d", g_port);
        m = CreateMutexA(NULL, FALSE, nom);
        if (!m) return 2;
        if (doublure) { if (zones(0)) return 2; suit_vram(); note("doublure prete, en attente", -1); }
        while (WaitForSingleObject(m, 100) == WAIT_TIMEOUT) { if (!doublure) { fprintf(stderr, "deja lance\n"); return 3; } suit_vram(); }
#else
        char nom[64];
        int m;
        snprintf(nom, sizeof nom, "/tmp/vram-secours-%d.verrou", g_port);
        m = open(nom, O_RDWR | O_CREAT, 0600);
        if (doublure) { if (zones(0)) return 2; suit_vram(); note("doublure prete, en attente", -1); }
        while (flock(m, LOCK_EX | LOCK_NB)) { if (!doublure) { fprintf(stderr, "deja lance\n"); return 3; } suit_vram(); dors_ms(100); }
#endif
        if (doublure) note("le programme principal a disparu : je reprends le disque ; blocs en attente :", (long long)(g_j->tete - g_j->queue));
        else if (zones(1)) return 2;
    }

    /* Decide de l'etat de la VRAM AVANT d'accepter Windows. */
    if (doublure && !g_j->vram_ouverte) note("VRAM rendue avant la reprise : elle reste libre", -1);
    else if (doublure && g_vram_tenue && g_vram_tenue == g_j->vram_numero) { vram_herite(); g_vram_active = 1; note("VRAM heritee, contenu intact", -1); }
    else {
        if (g_vram_tenue) { vram_libere(); g_vram_tenue = 0; }
        if (vram_demarre()) note("VRAM indisponible : service par le SSD seul", -1);
    }
    thread_lance(copieur, NULL);
    thread_lance(remplisseur, NULL);

    while ((l = ecoute(g_port)) == SOCK_INVALIDE) dors_ms(50);
    note("a l'ecoute, port", g_port);
    thread_lance(commandes, NULL);

    for (;;) {
        conn_t *c = NULL;
        sock_t s = accept(l, NULL, NULL);
        if (s == SOCK_INVALIDE) continue;
        regle_socket(s);
        verrou_prend(&g_verrou);
        for (i = 0; i < MAX_CONN && !c; i++) if (!g_conn[i].prise) { c = &g_conn[i]; c->prise = 1; c->s = s; g_stat.connexions++; }
        verrou_rend(&g_verrou);
        if (!c || thread_lance(connexion, c)) { if (c) c->prise = 0; sock_ferme(s); }
    }
}
