// What the add-on knows about the game's buffers, shaders, targets and queries, in a table of its own. Storing it with the objects
// (SetPrivateData) would cost memory requests and locks at every write to a settings buffer.
// Each object known here holds one reference to its note (SetPrivateDataInterface). When Windows destroys the object it lets go of the note, which takes
// itself out of the table before the address can be used again. Notes are never freed, only used again, so a look without the lock is safe.
// Lookups on any thread; the contents belong to the thread that writes to the object. Never call Direct3D while holding NT.lock. Included by main.c.
DEFINE_GUID(GUID_Note, 0x9d4e2c17, 0x35ab, 0x4f60, 0x8b, 0x27, 0x6e, 0x91, 0x0f, 0xc3, 0x5a, 0xd8);
#define CN_MAX 1024                              // settings buffers up to this size are kept in full
#define NT_SIZE 8192
enum { NOTE_NONE, NOTE_BUFFER, NOTE_OTHER, NOTE_SHADER, NOTE_VIEW, NOTE_QUERY };   // OTHER: a picture
typedef struct Note {
    // What nearly every question needs fits into the first 64 bytes, which the processor fetches in one go.
    const IUnknownVtbl *vt; volatile LONG ref; int kind;
    void *volatile obj;
    struct Note *volatile next;
    void *res;                                   // views: the picture behind them, only compared
    float *data; u32 size, valid;                // buffers; valid: bytes of the contents known (all or 0)
    union { u64 hash; struct { u32 bind, usage; }; };   // shaders; buffers
    u32 misc, cap;
    u32 plane;                                   // 1: the cutting plane in it is known to be off (objects.h)
    u32 w, h, fmt, dim; int back;                // views
    u32 bxAsk, bxAskGen, bxGen, bxAt, bxVal;            // box tests (boxes.h): the question of our own + 1 and its number; the set of boxes and the place in it
    u32 query, asked;                            // asked: the size the game wanted, if the buffer is larger (readpool.h)
} Note;
#define NT_STEP ((sizeof(Note) + 63) & ~(size_t)63)
_Static_assert(offsetof(Note, misc) <= 64, "the first 64 bytes");
static volatile LONG g_ntLive;                    // objects known
static struct { SRWLOCK lock; Note *volatile t[NT_SIZE]; Note *spare; u32 made; int off; } NT = { .lock = SRWLOCK_INIT };
#define NTH(p) ((u32)(((size_t)(p) >> 4) * 2654435761u) >> 19)

static HRESULT STDMETHODCALLTYPE ntQuery(IUnknown *u, REFIID id, void **o) { if (!o) return E_POINTER; if (!IsEqualGUID(id, &IID_IUnknown)) { *o = NULL; return E_NOINTERFACE; } InterlockedIncrement(&((Note *)u)->ref); *o = u; return S_OK; }
static ULONG STDMETHODCALLTYPE ntAdd(IUnknown *u) { return (ULONG)InterlockedIncrement(&((Note *)u)->ref); }
static ULONG STDMETHODCALLTYPE ntRelease(IUnknown *u) {
    Note *n = (Note *)u; LONG r = InterlockedDecrement(&n->ref);
    if (r || NT.off) return (ULONG)r;
    AcquireSRWLockExclusive(&NT.lock);
    Note *volatile *p = &NT.t[NTH(n->obj)];
    while (*p && *p != n) p = &(*p)->next;
    if (*p) { *p = n->next; InterlockedDecrement(&g_ntLive); }
    n->obj = NULL; n->next = NT.spare; NT.spare = n;
    ReleaseSRWLockExclusive(&NT.lock);
    return 0;
}
static const IUnknownVtbl kNoteVt = { .QueryInterface = ntQuery, .AddRef = ntAdd, .Release = ntRelease };

static Note *noteFind(void *obj) {               // NULL: not known
    Note *n = NT.t[NTH(obj)];
    if (!n) return NULL;
    if (n->obj == obj) return n;
    if (!n->next) return NULL;
    AcquireSRWLockExclusive(&NT.lock);           // further back in the row: it moves to the front, the next question is a quick one
    Note *volatile *h = &NT.t[NTH(obj)], *volatile *p = h;
    while (*p && (*p)->obj != obj) p = &(*p)->next;
    if ((n = *p) && p != h) { *p = n->next; n->next = *h; *h = n; }
    ReleaseSRWLockExclusive(&NT.lock);
    return n;
}
static Note *noteNew(void *obj, int kind) {
    AcquireSRWLockExclusive(&NT.lock);
    Note *n = NT.spare;
    if (n) NT.spare = n->next;
    ReleaseSRWLockExclusive(&NT.lock);
    if (!n) {                                    // 64 at a time, each on a border of 64 bytes
        char *p = _aligned_malloc(64 * NT_STEP, 64);
        if (!p) return NULL;
        memset(p, 0, 64 * NT_STEP);
        n = (Note *)p;
        AcquireSRWLockExclusive(&NT.lock);
        for (int i = 1; i < 64; i++) { Note *q = (Note *)(p + i * NT_STEP); q->next = NT.spare; NT.spare = q; }
        ReleaseSRWLockExclusive(&NT.lock);
    }
    float *data = n->data; u32 cap = n->cap;
    memset(n, 0, sizeof *n);
    n->data = data; n->cap = cap; n->vt = &kNoteVt; n->ref = 1; n->kind = kind;
    // Its place in the table comes last: before that nobody else can see it.
    if (FAILED(ID3D11DeviceChild_SetPrivateDataInterface((ID3D11DeviceChild *)obj, &GUID_Note, (IUnknown *)n))) { ntRelease((IUnknown *)n); return NULL; }
    AcquireSRWLockExclusive(&NT.lock);
    n->obj = obj; n->next = NT.t[NTH(obj)]; MemoryBarrier(); NT.t[NTH(obj)] = n; NT.made++;
    ReleaseSRWLockExclusive(&NT.lock);
    InterlockedIncrement(&g_ntLive);
    ntRelease((IUnknown *)n);                    // the object's reference is left
    return n;
}
// The note of a buffer or picture; made at the first question.
static Note *noteRes(ID3D11Resource *r) {
    Note *n = noteFind(r);
    if (n || !r) return n;
    D3D11_RESOURCE_DIMENSION dim; D3D11_BUFFER_DESC d = { 0 };
    ID3D11Resource_GetType(r, &dim);
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) ID3D11Buffer_GetDesc((ID3D11Buffer *)r, &d);
    if (!(n = noteNew(r, dim == D3D11_RESOURCE_DIMENSION_BUFFER ? NOTE_BUFFER : NOTE_OTHER))) return NULL;
    n->bind = d.BindFlags; n->usage = d.Usage; n->size = d.ByteWidth; n->misc = d.MiscFlags; n->dim = dim;
    return n;
}
#define NOTE_CB(n) ((n) && (n)->kind == NOTE_BUFFER && (n)->bind == D3D11_BIND_CONSTANT_BUFFER)

// ---------- contents of settings buffers ----------
static u64 g_ntWrites, g_ntSame;                             // writes to settings buffers; those left out because the buffer already held just that
static struct { ID3D11Resource *r; Note *n; void *p; } g_cnMap[8];     // mapped right now, only on the drawing thread
static void noteFull(Note *n, const void *p) {   // all of it was written; p NULL: with something unknown
    n->valid = 0; n->plane = 0;
    if (!p) return;
    if (n->size >= 146 * 16) { const float *f = (const float *)p + 145 * 4; n->plane = f[0] == 0 && f[1] == 0 && f[2] == 0 && f[3] == 0; }
    if (n->size > CN_MAX) return;
    if (n->cap < n->size) { free(n->data); n->data = malloc(n->size); n->cap = n->data ? n->size : 0; if (!n->data) return; }
    memcpy(n->data, p, n->size); n->valid = n->size;
}
// The game writes to it (UpdateSubresource). 1: exactly this is in it already.
static int noteWrite(Note *n, const D3D11_BOX *x, const void *p) {
    // With a box: Direct3D and this driver don't always do what one would expect with settings buffers then (notetest.c, also without the add-on), even if the box covers all of it. So it counts as unknown.
    if (x) { noteFull(n, NULL); return 0; }
    if (n->valid && !memcmp(n->data, p, n->size)) return 1;
    noteFull(n, p);
    return 0;
}
static void noteMapped(ID3D11Resource *r, Note *n, D3D11_MAP t, void *p) {
    noteFull(n, NULL);
    if (t == D3D11_MAP_WRITE_DISCARD) for (int i = 0; i < 8; i++) if (!g_cnMap[i].r) { g_cnMap[i].r = r; g_cnMap[i].n = n; g_cnMap[i].p = p; return; }
}
static void noteUnmapped(ID3D11Resource *r) { for (int i = 0; i < 8; i++) if (g_cnMap[i].r == r) { noteFull(g_cnMap[i].n, g_cnMap[i].p); g_cnMap[i].r = NULL; } }
// Copies `n` rows of 4 numbers from row `first` on. 0: contents not known.
static int cbPeek(ID3D11Buffer *b, u32 first, u32 n, float (*out)[4]) {
    Note *k = b ? noteFind(b) : NULL;
    if (!k || !k->valid || (first + n) * 16 > k->valid) return 0;
    memcpy(out, k->data + first * 4, n * 16);
    return 1;
}
