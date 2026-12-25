/* vram_carte.cpp - la memoire d'une carte graphique, par Direct3D 12 (deja dans Windows).
 *
 * Aucun pilote a ajouter : c'est le pilote normal de la carte qui travaille.
 * Sans carte graphique, "VRAM_LOGICIELLE=1" utilise la carte logicielle de Windows (WARP) :
 * meme programme, mais la "VRAM" est alors de la RAM. Ne prouve pas la vitesse.
 *
 * DEUX programmes : l'"ouvrier" (disque --carte) parle a la carte graphique ; le disque ne
 * charge jamais le pilote graphique. Si la carte se bloque ou plante, le disque n'attend que
 * DELAI_MS puis lit le SSD. Si le disque meurt, l'ouvrier garde la VRAM pour la doublure.
 * (Etape B, essais 2 et 3 : tout dans un seul programme, Windows se figeait quand on le tuait.) */
#include "partage.h"
#include <d3d12.h>
#include <dxgi1_6.h>
#include "vram.h"

#define MORCEAU (512ull << 20)      /* la VRAM est prise par zones de 512 Mo */
#define MAX_MORCEAUX 128
#define ETAGE (512u << 10)          /* plus gros transfert */
#define DELAI_MS 100
#define COURT_US 150                /* attente active avant de dormir */

enum { LIBRE, DEMANDEE, FAITE, RATEE, ABANDONNEE };
enum { ECRIRE, LIRE, FERMER };

/* Vu par le disque et par l'ouvrier, verrouille en RAM. */
typedef struct {
    volatile LONG etat, op, pret;       /* pret : 1 = carte prete, -1 = echec */
    volatile DWORD maitre;              /* programme qui sert le disque en ce moment */
    volatile uint32_t n;
    volatile uint64_t ou;
    volatile DWORD ouvrier;
    char nom[160], message[200];
} commun_t;
#define DONNEES 4096u                   /* les donnees suivent l'en-tete */
#define DELAI_PRET 90000

typedef struct {
    ID3D12Device *dev;
    ID3D12CommandQueue *file;
    ID3D12CommandAllocator *alloc;
    ID3D12GraphicsCommandList *liste;
    ID3D12Fence *borne;
    uint64_t valeur;
    ID3D12Heap *tas[MAX_MORCEAUX];
    ID3D12Resource *zone[MAX_MORCEAUX], *montee, *descente;
    uint8_t *p_montee, *p_descente;
    uint32_t morceaux;
    uint64_t octets;
    HANDLE ev_borne;
    int op;
    uint64_t ou;
    uint32_t n;
} carte_t;

static commun_t *g_dit;                 /* ouvrier : ou ecrire ses messages */
static char g_nom[160] = "aucune carte";

template <class T> static void lache(T *&p) { if (p) { p->Release(); p = NULL; } }

static int erreur(const char *quoi, HRESULT r) {
    if (g_dit) snprintf(g_dit->message, sizeof g_dit->message, "%s : 0x%08lx", quoi, (unsigned long)r);
    return -1;
}

const char *vram_nom(void) { return g_nom; }

uint64_t vram_ram(uint64_t octets) { (void)octets; return 0; }   /* la carte vit dans un autre programme */

static IDXGIAdapter1 *choisit(IDXGIFactory4 *f) {
    IDXGIAdapter1 *a = NULL, *mieux = NULL;
    DXGI_ADAPTER_DESC1 d;
    SIZE_T taille = 0;
    UINT i;
    char v[8];
    if (GetEnvironmentVariableA("VRAM_LOGICIELLE", v, sizeof v)) {
        f->EnumWarpAdapter(IID_PPV_ARGS(&mieux));
        snprintf(g_nom, sizeof g_nom, "LOGICIELLE (WARP, donc de la RAM)");
        return mieux;
    }
    for (i = 0; f->EnumAdapters1(i, &a) == S_OK; i++) {
        a->GetDesc1(&d);
        if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d.DedicatedVideoMemory > taille) {
            lache(mieux);
            mieux = a; a = NULL;
            taille = d.DedicatedVideoMemory;
            snprintf(g_nom, sizeof g_nom, "%ls, %llu Mo", d.Description, (unsigned long long)(taille >> 20));
        }
        lache(a);
    }
    return mieux;
}

static HRESULT tampon(carte_t *c, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES etat, ID3D12Resource **r, uint8_t **p) {
    D3D12_HEAP_PROPERTIES h = {};
    D3D12_RESOURCE_DESC d = {};
    HRESULT e;
    h.Type = type;
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = ETAGE; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    e = c->dev->CreateCommittedResource(&h, D3D12_HEAP_FLAG_NONE, &d, etat, NULL, IID_PPV_ARGS(r));
    return FAILED(e) ? e : (*r)->Map(0, NULL, (void **)p);
}

static void detruit(carte_t *c) {
    int i;
    for (i = 0; i < MAX_MORCEAUX; i++) {
        lache(c->zone[i]);
        lache(c->tas[i]);
    }
    lache(c->montee); lache(c->descente); lache(c->borne); lache(c->liste); lache(c->alloc); lache(c->file); lache(c->dev);
    if (c->ev_borne) CloseHandle(c->ev_borne);
}

/* Une copie sur la carte, attendue jusqu'au bout. Seulement dans le fil de la carte. */
static int copie(carte_t *c) {
    ID3D12CommandList *l = c->liste;
    uint64_t ou = c->ou, fait = 0;
    HRESULT r;
    if (FAILED(r = c->alloc->Reset()) || FAILED(r = c->liste->Reset(c->alloc, NULL))) return erreur("liste", r);
    while (fait < c->n) {
        uint64_t dans = (ou + fait) % MORCEAU, m = c->n - fait;
        ID3D12Resource *z = c->zone[(ou + fait) / MORCEAU];
        if (m > MORCEAU - dans) m = MORCEAU - dans;
        if (c->op == ECRIRE) c->liste->CopyBufferRegion(z, dans, c->montee, fait, m);
        else c->liste->CopyBufferRegion(c->descente, fait, z, dans, m);
        fait += m;
    }
    if (FAILED(r = c->liste->Close())) return erreur("fermeture de liste", r);
    c->file->ExecuteCommandLists(1, &l);
    if (FAILED(r = c->file->Signal(c->borne, ++c->valeur))) return erreur("signal", r);
    {
        double t0 = maintenant_ms();
        while (c->borne->GetCompletedValue() < c->valeur) {
            if (maintenant_ms() - t0 < COURT_US / 1000.0) { YieldProcessor(); continue; }
            if (FAILED(r = c->borne->SetEventOnCompletion(c->valeur, c->ev_borne))) return erreur("attente", r);
            WaitForSingleObject(c->ev_borne, 1000);
        }
    }
    if (c->borne->GetCompletedValue() == UINT64_MAX) return erreur("carte perdue", c->dev->GetDeviceRemovedReason());
    return 0;
}

/* Ouvrier : prend la VRAM. 0 = reussi. */
static int prend(carte_t *c, uint64_t octets) {
    IDXGIFactory4 *f = NULL;
    IDXGIAdapter1 *a = NULL;
    IDXGIAdapter3 *a3 = NULL;
    D3D12_COMMAND_QUEUE_DESC q = {};
    HRESULT r;
    uint32_t i;
    int e = -1;
    c->octets = octets;
    c->morceaux = (uint32_t)((octets + MORCEAU - 1) / MORCEAU);
    if (FAILED(r = CreateDXGIFactory1(IID_PPV_ARGS(&f)))) { erreur("DXGI", r); goto fin; }
    a = choisit(f);
    if (!a) { erreur("aucune carte graphique", 0); goto fin; }
    if (FAILED(r = D3D12CreateDevice(a, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&c->dev)))) { erreur("Direct3D 12", r); goto fin; }
    if (SUCCEEDED(a->QueryInterface(IID_PPV_ARGS(&a3)))) {
        DXGI_QUERY_VIDEO_MEMORY_INFO v = {};
        if (SUCCEEDED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &v))) {
            snprintf(g_dit->message, sizeof g_dit->message, "Windows nous en accorde %llu Mo, deja pris %llu Mo",
                     (unsigned long long)(v.Budget >> 20), (unsigned long long)(v.CurrentUsage >> 20));
            if (v.Budget < v.CurrentUsage + octets) goto fin;
        }
    }
    q.Type = D3D12_COMMAND_LIST_TYPE_COPY;      /* moteur de copie : ne derange pas l'affichage */
    if (FAILED(r = c->dev->CreateCommandQueue(&q, IID_PPV_ARGS(&c->file))) ||
        FAILED(r = c->dev->CreateCommandAllocator(q.Type, IID_PPV_ARGS(&c->alloc))) ||
        FAILED(r = c->dev->CreateCommandList(0, q.Type, c->alloc, NULL, IID_PPV_ARGS(&c->liste))) ||
        FAILED(r = c->liste->Close()) ||
        FAILED(r = c->dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&c->borne))) ||
        FAILED(r = tampon(c, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, &c->montee, &c->p_montee)) ||
        FAILED(r = tampon(c, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, &c->descente, &c->p_descente))) {
        erreur("preparation", r); goto fin;
    }
    for (i = 0; i < c->morceaux; i++) {
        uint64_t t = i + 1 < c->morceaux ? MORCEAU : octets - i * MORCEAU;
        D3D12_RESOURCE_DESC d = {};
        D3D12_HEAP_DESC hd = {};
        hd.SizeInBytes = t;
        hd.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
        hd.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;
        if (FAILED(r = c->dev->CreateHeap(&hd, IID_PPV_ARGS(&c->tas[i])))) { erreur("reservation de VRAM", r); goto fin; }
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = t; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(r = c->dev->CreatePlacedResource(c->tas[i], 0, &d, D3D12_RESOURCE_STATE_COMMON, NULL, IID_PPV_ARGS(&c->zone[i])))) { erreur("zone de VRAM", r); goto fin; }
    }
    c->ev_borne = CreateEventA(NULL, FALSE, FALSE, NULL);
    e = 0;
fin:
    lache(a3); lache(a); lache(f);
    return e;
}

static void noms(char *z, char *d, char *f, int port, uint32_t numero) {
    snprintf(z, 80, "vram-secours-%d-carte-%u", port, numero);
    snprintf(d, 80, "Global\\vram-secours-%d-demande-%u", port, numero);
    snprintf(f, 80, "Global\\vram-secours-%d-fait-%u", port, numero);
}

/* Le programme "disque --carte". Vit tant qu'un disque se sert de lui. */
int vram_ouvrier(uint64_t octets, int port, uint32_t numero) {
    static carte_t c;
    char nz[80], nd[80], nf[80];
    zone_t z;
    commun_t *k;
    uint8_t *donnees;
    HANDLE ed, ef, maitre = NULL;
    DWORD qui = 0;
    double orphelin = 0;
    /* De la place garantie en RAM. La carte logicielle garde en plus toute la "VRAM" chez elle. */
    SIZE_T min = ((SIZE_T)256 << 20) + (GetEnvironmentVariableA("VRAM_LOGICIELLE", NULL, 0) ? (SIZE_T)octets : 0);
    SetProcessWorkingSetSizeEx(GetCurrentProcess(), min, min + ((SIZE_T)512 << 20), QUOTA_LIMITS_HARDWS_MIN_ENABLE | QUOTA_LIMITS_HARDWS_MAX_DISABLE);
    noms(nz, nd, nf, port, numero);
    if (zone_ouvre(&z, nz, DONNEES + ETAGE, 0)) return 2;
    ed = OpenEventA(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, nd);
    ef = OpenEventA(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, nf);
    if (!ed || !ef) return 2;
    k = g_dit = (commun_t *)z.p;
    donnees = (uint8_t *)z.p + DONNEES;
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    if (prend(&c, octets)) { InterlockedExchange(&k->pret, -1); SetEvent(ef); detruit(&c); return 3; }
    memcpy(k->nom, g_nom, sizeof g_nom);
    InterlockedExchange(&k->pret, 1);
    SetEvent(ef);
    for (;;) {
        double t0 = maintenant_ms();
        int e;
        while (k->etat != DEMANDEE) {
            if (maintenant_ms() - t0 < COURT_US / 1000.0) { YieldProcessor(); continue; }
            WaitForSingleObject(ed, 500);
            if (qui != k->maitre) {                 /* la doublure a pris la suite */
                if (maitre) CloseHandle(maitre);
                qui = k->maitre;
                maitre = OpenProcess(SYNCHRONIZE, FALSE, qui);
            }
            if (!maitre || WaitForSingleObject(maitre, 0) == WAIT_OBJECT_0) {
                if (!orphelin) orphelin = maintenant_ms();
                if (maintenant_ms() - orphelin > 120000) { detruit(&c); return 0; }     /* plus personne : rend la VRAM */
            } else orphelin = 0;
        }
        if (k->op == FERMER) { detruit(&c); return 0; }
        c.op = k->op; c.ou = k->ou; c.n = k->n;
        if (c.n > ETAGE || c.ou + c.n > c.octets) e = -1;
        else {
            if (c.op == ECRIRE) memcpy(c.p_montee, donnees, c.n);
            e = copie(&c);
            if (!e && c.op == LIRE) memcpy(donnees, c.p_descente, c.n);
        }
        if (InterlockedCompareExchange(&k->etat, e ? RATEE : FAITE, DEMANDEE) != DEMANDEE)
            InterlockedExchange(&k->etat, LIBRE);          /* plus personne n'attend */
        SetEvent(ef);
    }
}

/* ------------------------------------------------ cote disque : aucun appel graphique */
static struct { zone_t z; commun_t *k; uint8_t *d; HANDLE ed, ef, ouvrier; uint64_t octets; } g_c;
static HANDLE g_part;       /* ouvrier en train de rendre la VRAM */

/* Confie un travail a l'ouvrier. 0 = fait, 1 = trop lent, -1 = panne. */
static int demande(int op, uint64_t ou, uint32_t n) {
    commun_t *k = g_c.k;
    double t0 = maintenant_ms();
    k->op = op; k->ou = ou; k->n = n;
    ResetEvent(g_c.ef);
    InterlockedExchange(&k->etat, DEMANDEE);
    SetEvent(g_c.ed);
    while (k->etat == DEMANDEE) {
        double t = maintenant_ms() - t0;
        if (t < COURT_US / 1000.0) { YieldProcessor(); continue; }
        if (t >= DELAI_MS) {
            if (InterlockedCompareExchange(&k->etat, ABANDONNEE, DEMANDEE) == DEMANDEE)
                return WaitForSingleObject(g_c.ouvrier, 0) == WAIT_OBJECT_0 ? -1 : 1;
            break;
        }
        WaitForSingleObject(g_c.ef, (DWORD)(DELAI_MS - t) + 1);
    }
    return k->etat == FAITE ? 0 : -1;
}

/* Une demande d'avant (abandonnee, ou laissee par un disque mort) n'est pas finie ? 1 = occupe, -1 = mort. */
static int occupe(void) {
    if (g_c.k->etat != ABANDONNEE && g_c.k->etat != DEMANDEE) return 0;
    return WaitForSingleObject(g_c.ouvrier, 0) == WAIT_OBJECT_0 ? -1 : 1;
}

static void oublie(void) {
    zone_ferme(&g_c.z);
    if (g_c.ed) CloseHandle(g_c.ed);
    if (g_c.ef) CloseHandle(g_c.ef);
    if (g_c.ouvrier) CloseHandle(g_c.ouvrier);
    memset(&g_c, 0, sizeof g_c);
}

int vram_reserve(uint64_t octets, int port, int neuve, uint32_t numero) {
    char nz[80], nd[80], nf[80], moi[MAX_PATH], l[MAX_PATH + 160];
    double t0 = maintenant_ms();
    octets = (octets + 65535) / 65536 * 65536;
    if (!octets || octets > MAX_MORCEAUX * MORCEAU) return -1;
    noms(nz, nd, nf, port, numero);
    if (zone_ouvre(&g_c.z, nz, DONNEES + ETAGE, neuve)) return -1;
    g_c.k = (commun_t *)g_c.z.p;
    g_c.d = (uint8_t *)g_c.z.p + DONNEES;
    g_c.octets = octets;
    g_c.ed = CreateEventA(NULL, FALSE, FALSE, nd);
    g_c.ef = CreateEventA(NULL, FALSE, FALSE, nf);
    if (!g_c.ed || !g_c.ef) { oublie(); return -1; }
    if (neuve) {
        STARTUPINFOA si = {};
        PROCESS_INFORMATION pi = {};
        si.cb = sizeof si;
        g_c.k->maitre = GetCurrentProcessId();
        GetModuleFileNameA(NULL, moi, sizeof moi);
        snprintf(l, sizeof l, "\"%s\" --carte %u --vram-mo %llu --port %d", moi, numero, (unsigned long long)(octets >> 20), port);
        if (!CreateProcessA(moi, l, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) { oublie(); return -1; }
        CloseHandle(pi.hThread);
        g_c.ouvrier = pi.hProcess;
        g_c.k->ouvrier = pi.dwProcessId;
    } else {
        /* La doublure retrouve l'ouvrier par son numero, note dans la zone commune. */
        g_c.ouvrier = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, g_c.k->ouvrier);
        if (!g_c.ouvrier) { oublie(); return -1; }
    }
    while (!g_c.k->pret && maintenant_ms() - t0 < DELAI_PRET && WaitForSingleObject(g_c.ouvrier, 20) == WAIT_TIMEOUT) { }
    if (g_c.k->pret != 1) {
        fprintf(stderr, "[carte] VRAM refusee : %s\n", g_c.k->message[0] ? g_c.k->message : "l'ouvrier ne repond pas");
        fflush(stderr);
        if (neuve) TerminateProcess(g_c.ouvrier, 1);
        oublie();
        return -1;
    }
    if (neuve) {
        printf("[carte] %s ; %s\n", g_c.k->nom, g_c.k->message);
        fflush(stdout);
    }
    memcpy(g_nom, g_c.k->nom, sizeof g_nom);
    return 0;
}

/* La doublure prend la suite : l'ouvrier doit savoir qui surveiller. */
void vram_herite(void) { if (g_c.k) g_c.k->maitre = GetCurrentProcessId(); }

/* N'attend jamais : l'ouvrier rend la VRAM en se terminant, meme de force. */
void vram_libere(void) {
    if (!g_c.k) return;
    if (g_c.k->maitre == GetCurrentProcessId()) {
        if (occupe()) TerminateProcess(g_c.ouvrier, 1);
        else {
            g_c.k->op = FERMER;
            InterlockedExchange(&g_c.k->etat, DEMANDEE);
            SetEvent(g_c.ed);
        }
        if (g_part) CloseHandle(g_part);
        g_part = g_c.ouvrier;
        g_c.ouvrier = NULL;
    }
    oublie();
}

int vram_rendue(int ms) {
    if (!g_part) return 1;
    if (WaitForSingleObject(g_part, (DWORD)ms) == WAIT_TIMEOUT) return 0;
    CloseHandle(g_part);
    g_part = NULL;
    return 1;
}

int vram_ecrit(uint64_t ou, const void *d, uint32_t n) {
    int o;
    if (!g_c.k || ou + n > g_c.octets || n > ETAGE) return -1;
    if ((o = occupe()) != 0) return o;
    memcpy(g_c.d, d, n);
    return demande(ECRIRE, ou, n);
}

int vram_lit(uint64_t ou, void *d, uint32_t n) {
    int r;
    if (!g_c.k || ou + n > g_c.octets || n > ETAGE) return -1;
    if ((r = occupe()) != 0) return r;
    r = demande(LIRE, ou, n);
    if (!r) memcpy(d, g_c.d, n);
    return r;
}
