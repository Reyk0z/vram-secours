/* vram_carte.cpp - la memoire d'une carte graphique, par Direct3D 12 (deja dans Windows).
 *
 * Aucun pilote a ajouter : c'est le pilote normal de la carte qui travaille.
 * Sans carte graphique, "VRAM_LOGICIELLE=1" utilise la carte logicielle de Windows (WARP) :
 * meme programme, mais la "VRAM" est alors de la RAM. Ne prouve pas la vitesse.
 *
 * Tout ce qui touche la carte se fait dans un fil a part. Si Windows range un morceau du
 * pilote graphique dans NOTRE pagefile, ce fil se bloque ; celui qui sert Windows, lui,
 * n'attend que DELAI_MS puis lit le SSD, ce qui debloque la carte. */
#include "plateforme.h"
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

typedef struct {
    ID3D12Device *dev;
    ID3D12CommandQueue *file;
    ID3D12CommandAllocator *alloc;
    ID3D12GraphicsCommandList *liste;
    ID3D12Fence *borne;
    uint64_t valeur;
    ID3D12Heap *tas[MAX_MORCEAUX];
    ID3D12Resource *zone[MAX_MORCEAUX], *montee, *descente;
    HANDLE partage[MAX_MORCEAUX];
    uint8_t *p_montee, *p_descente;
    uint32_t morceaux;
    uint64_t octets;
    HANDLE ev_demande, ev_fait, ev_borne;
    volatile LONG etat, a_fermer;
    int op;
    uint64_t ou;
    uint32_t n;
} carte_t;

static carte_t *g_c;
static volatile LONG g_tenues;      /* cartes pas encore completement rendues */
static char g_nom[160] = "aucune carte";

template <class T> static void lache(T *&p) { if (p) { p->Release(); p = NULL; } }

static int erreur(const char *quoi, HRESULT r) {
    fprintf(stderr, "[carte] %s : 0x%08lx\n", quoi, (unsigned long)r);
    fflush(stderr);
    return -1;
}

const char *vram_nom(void) { return g_nom; }

/* Le pilote graphique travaille dans notre programme : il lui faut de la place qui ne parte jamais sur disque.
 * La carte logicielle, elle, garde toute la "VRAM" dans notre programme : il faut la compter aussi. */
uint64_t vram_ram(uint64_t octets) {
    return (512ull << 20) + (GetEnvironmentVariableA("VRAM_LOGICIELLE", NULL, 0) ? octets : 0);
}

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
    uint32_t i;
    for (i = 0; i < MAX_MORCEAUX; i++) {
        lache(c->zone[i]);
        lache(c->tas[i]);
        if (c->partage[i]) CloseHandle(c->partage[i]);
    }
    lache(c->montee); lache(c->descente); lache(c->borne); lache(c->liste); lache(c->alloc); lache(c->file); lache(c->dev);
    if (c->ev_borne) CloseHandle(c->ev_borne);
    /* ev_demande et ev_fait restent : un appelant en retard peut encore les regarder. */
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

static DWORD WINAPI fil_carte(void *a) {
    carte_t *c = (carte_t *)a;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    for (;;) {
        double t0 = maintenant_ms();
        int r;
        while (c->etat != DEMANDEE) {
            if (maintenant_ms() - t0 < COURT_US / 1000.0) { YieldProcessor(); continue; }
            WaitForSingleObject(c->ev_demande, 500);      /* reveil regulier : ce fil reste en RAM */
        }
        if (c->op == FERMER) {
            detruit(c);
            InterlockedDecrement(&g_tenues);
            return 0;
        }
        r = copie(c);
        if (InterlockedCompareExchange(&c->etat, r ? RATEE : FAITE, DEMANDEE) != DEMANDEE) {
            if (c->a_fermer) { detruit(c); InterlockedDecrement(&g_tenues); return 0; }     /* rendue pendant que la carte etait bloquee */
            InterlockedExchange(&c->etat, LIBRE);          /* plus personne n'attend */
        }
        SetEvent(c->ev_fait);
    }
}

/* Confie un travail au fil de la carte. 0 = fait, 1 = trop lent, -1 = panne. */
static int demande(carte_t *c, int op, uint64_t ou, uint32_t n, DWORD delai) {
    double t0 = maintenant_ms();
    c->op = op; c->ou = ou; c->n = n;
    ResetEvent(c->ev_fait);
    InterlockedExchange(&c->etat, DEMANDEE);
    SetEvent(c->ev_demande);
    while (c->etat == DEMANDEE) {
        double t = maintenant_ms() - t0;
        if (t < COURT_US / 1000.0) { YieldProcessor(); continue; }
        if (t >= delai) {
            if (InterlockedCompareExchange(&c->etat, ABANDONNEE, DEMANDEE) == DEMANDEE) return 1;
            break;
        }
        WaitForSingleObject(c->ev_fait, (DWORD)(delai - t) + 1);
    }
    return c->etat == FAITE ? 0 : -1;
}

int vram_reserve(uint64_t octets, int port, int neuve, uint32_t numero) {
    carte_t *c;
    IDXGIFactory4 *f = NULL;
    IDXGIAdapter1 *a = NULL;
    IDXGIAdapter3 *a3 = NULL;
    D3D12_COMMAND_QUEUE_DESC q = {};
    HRESULT r;
    uint32_t i;
    DWORD fil;
    HANDLE h;
    if (g_c) vram_libere();
    octets = (octets + 65535) / 65536 * 65536;
    if (!octets || octets > MAX_MORCEAUX * MORCEAU) return -1;
    c = (carte_t *)VirtualAlloc(NULL, sizeof *c, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!c) return -1;
    c->octets = octets;
    c->morceaux = (uint32_t)((octets + MORCEAU - 1) / MORCEAU);
    if (FAILED(r = CreateDXGIFactory1(IID_PPV_ARGS(&f)))) { erreur("DXGI", r); goto rate; }
    a = choisit(f);
    if (!a) { erreur("aucune carte graphique", 0); goto rate; }
    if (FAILED(r = D3D12CreateDevice(a, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&c->dev)))) { erreur("Direct3D 12", r); goto rate; }
    if (neuve && SUCCEEDED(a->QueryInterface(IID_PPV_ARGS(&a3)))) {
        DXGI_QUERY_VIDEO_MEMORY_INFO v = {};
        if (SUCCEEDED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &v))) {
            printf("[carte] %s ; Windows nous en accorde %llu Mo, deja pris %llu Mo\n", g_nom,
                   (unsigned long long)(v.Budget >> 20), (unsigned long long)(v.CurrentUsage >> 20));
            fflush(stdout);
            if (v.Budget < v.CurrentUsage + octets) { erreur("pas assez de VRAM libre", 0); goto rate; }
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
        erreur("preparation", r); goto rate;
    }
    for (i = 0; i < c->morceaux; i++) {
        uint64_t t = i + 1 < c->morceaux ? MORCEAU : octets - i * MORCEAU;
        D3D12_RESOURCE_DESC d = {};
        wchar_t nom[96];
        swprintf(nom, 96, L"Global\\vram-secours-%d-carte-%u-%u", port, numero, i);
        if (neuve) {
            D3D12_HEAP_DESC hd = {};
            hd.SizeInBytes = t;
            hd.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
            hd.Flags = D3D12_HEAP_FLAG_SHARED | D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;
            if (FAILED(r = c->dev->CreateHeap(&hd, IID_PPV_ARGS(&c->tas[i])))) { erreur("reservation de VRAM", r); goto rate; }
            if (FAILED(r = c->dev->CreateSharedHandle(c->tas[i], NULL, GENERIC_ALL, nom, &c->partage[i]))) { erreur("partage de VRAM", r); goto rate; }
        } else {
            if (FAILED(r = c->dev->OpenSharedHandleByName(nom, GENERIC_ALL, &h))) { erreur("VRAM de l'autre programme introuvable", r); goto rate; }
            r = c->dev->OpenSharedHandle(h, IID_PPV_ARGS(&c->tas[i]));
            c->partage[i] = h;
            if (FAILED(r)) { erreur("ouverture de la VRAM partagee", r); goto rate; }
        }
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = t; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(r = c->dev->CreatePlacedResource(c->tas[i], 0, &d, D3D12_RESOURCE_STATE_COMMON, NULL, IID_PPV_ARGS(&c->zone[i])))) { erreur("zone de VRAM", r); goto rate; }
    }
    c->ev_demande = CreateEventA(NULL, FALSE, FALSE, NULL);
    c->ev_fait = CreateEventA(NULL, FALSE, FALSE, NULL);
    c->ev_borne = CreateEventA(NULL, FALSE, FALSE, NULL);
    InterlockedIncrement(&g_tenues);
    h = CreateThread(NULL, 0, fil_carte, c, 0, &fil);
    if (!h) { InterlockedDecrement(&g_tenues); goto rate; }
    CloseHandle(h);
    lache(a3); lache(a); lache(f);
    g_c = c;
    return 0;
rate:
    lache(a3); lache(a); lache(f);
    detruit(c);
    VirtualFree(c, 0, MEM_RELEASE);
    return -1;
}

/* La carte est rendue par son propre fil : celui qui sert Windows n'attend jamais. */
void vram_libere(void) {
    carte_t *c = g_c;
    g_c = NULL;
    if (!c) return;
    InterlockedExchange(&c->a_fermer, 1);       /* si une copie traine, le fil fermera juste apres */
    if (c->etat == ABANDONNEE) return;
    c->op = FERMER;
    InterlockedExchange(&c->etat, DEMANDEE);
    SetEvent(c->ev_demande);
}

int vram_rendue(int ms) {
    double t0 = maintenant_ms();
    while (g_tenues && maintenant_ms() - t0 < ms) Sleep(1);
    return !g_tenues;
}

int vram_ecrit(uint64_t ou, const void *d, uint32_t n) {
    carte_t *c = g_c;
    if (!c || ou + n > c->octets || n > ETAGE) return -1;
    if (c->etat == ABANDONNEE) return 1;
    memcpy(c->p_montee, d, n);
    return demande(c, ECRIRE, ou, n, DELAI_MS);
}

int vram_lit(uint64_t ou, void *d, uint32_t n) {
    carte_t *c = g_c;
    int r;
    if (!c || ou + n > c->octets || n > ETAGE) return -1;
    if (c->etat == ABANDONNEE) return 1;
    r = demande(c, LIRE, ou, n, DELAI_MS);
    if (!r) memcpy(d, c->p_descente, n);
    return r;
}
