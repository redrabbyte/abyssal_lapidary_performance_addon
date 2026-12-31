// Shaders that are made on the player's computer, because parts of them are the game's own code. The folder perf_addon\recipes has our part as source; where it says #include "game/..."
// the instructions are taken from the shader the game loads (gamecode.h). Windows' shader compiler puts them together, in a thread of its own, the first time an option needs them.
// The result is kept in perf_addon\made, together with a number for everything it was made from, and made again when that changes. Until it is there, the game draws with its own shader.
// Nothing of the game is stored here: a shader is recognised by a hash of its code. After an update of the game that hash may be another one; then rcSee compares the shape (gcShape), and
// only a shader with the very same instructions is taken for the old one. Rows of constants that moved are followed. Everything else is left to the game. Included by main.c.
#include <d3dcompiler.h>
#include "gamecode.h"
#define RC_VERSION 1                             // to be raised when gamecode.h writes something else
typedef struct { const char *name; u64 hash, shape; char kind; int at; u32 row; } RcGame;    // row: instruction `at` has to read this row of constants, because other parts of the add-on count on it
enum { RG_OBJECT, RG_REFLECT = 6, RG_STONE, RG_N };
static const RcGame kRcGame[RG_N] = {
    { "object1", 0x777e70b29eede5f5ull, 0x00d4e7d40752d27cull, 'v', 93, 145 }, { "object2", 0xd48308306039047aull, 0xadf9bec164ac662bull, 'v', 105, 145 }, { "object3", 0x43a87e63ed813201ull, 0x2157cddc2de369eeull, 'v', 108, 145 },
    { "object4", 0x335d2e1256aba8c5ull, 0x5f6163cc13ccefb7ull, 'v', 135, 145 }, { "object5", 0x08c93b9a7907ba69ull, 0x4493c247574d0efeull, 'v', 133, 145 }, { "object6", 0x70eee4cec666b888ull, 0x0ba368951e0e2e10ull, 'v', 142, 145 },
    { "reflections", 0x8e2d98df0f20f391ull, 0x4f2829adabaeda64ull, 'p', -1, 0 }, { "stones", 0x7ee6a108060c794dull, 0xaad9290b2dd7acedull, 'p', 65, 0 } };
typedef struct { const char *name, *file, *profile; int game; const char *def[3]; int same; } RcItem;    // same: 1 the outputs, 2 the inputs have to lie in the same registers as the game's
enum { RI_QUICK, RI_PLACE = 12, RI_REFLECT_V, RI_REFLECT, RI_STONE = RI_REFLECT + 4, RI_N };
#define QUICK(n, g) { "object" #n, "objects\\quick.hlsl", "vs_5_0", g, { "KIND=" #n }, 1 }, { "object" #n "-noclip", "objects\\quick.hlsl", "vs_5_0", g, { "KIND=" #n, "NO_CLIP" }, 1 }
#define REFLECT(n, ...) { "reflect" #n, "reflect\\fast.hlsl", "ps_5_0", RG_REFLECT, { __VA_ARGS__ }, 0 }
static const RcItem kRcItem[RI_N] = { QUICK(1, 0), QUICK(2, 1), QUICK(3, 2), QUICK(4, 3), QUICK(5, 4), QUICK(6, 5), { "place", "objects\\place.hlsl", "cs_5_0", 3, { 0 }, 0 },
    { "reflect-v", "reflect\\fast.hlsl", "vs_5_0", RG_REFLECT, { "VERTEX" }, 0 }, REFLECT(0, NULL), REFLECT(1, "PICAO"), REFLECT(2, "PICSSR"), REFLECT(3, "PICAO", "PICSSR"),
    { "stone", "gem\\gem.hlsl", "ps_5_0", RG_STONE, { 0 }, 3 } };
static struct { volatile LONG have; u64 hash; GcShader *s; } g_rcGame[RG_N];                             // have: 0 not seen, 1 being read, 2 there
static struct { volatile LONG state; void *p; u32 n; } g_rcItem[RI_N];                                  // state: 0 not asked for, 1 wanted, 2 there, 3 not possible
static HANDLE g_rcWake; static volatile LONG g_rcRuns;

static u64 rcHash(u64 h, const void *p, size_t n) { for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 1099511628211ull; return h; }
static int rcFits(const RcGame *g, const GcShader *s) {
    if (s->shape != g->shape || g->at >= s->n) return 0;
    if (g->at < 0) return 1;
    for (int k = 0; k < s->i[g->at].n; k++) if (s->i[g->at].o[k].type == O_CB && s->i[g->at].o[k].ix[1].at == g->row) return 1;
    return 0;
}
// The game creates a shader; any thread. Returns the hash it goes by from now on.
static u64 rcSee(u64 h, const void *code, size_t len, char kind) {
    int k = -1; GcShader *s = NULL;
    for (int i = 0; i < RG_N && k < 0; i++) if (kRcGame[i].hash == h) k = i;
    if (k >= 0 ? g_rcGame[k].have != 0 : kind != 'v' && kind != 'p') return h;
    if (k < 0) {                                 // one of ours in a new version?
        int missing = 0; for (int i = 0; i < RG_N; i++) missing |= !g_rcGame[i].have && kRcGame[i].kind == kind;
        if (!missing || len < 3000 || len > 40000 || !(s = gcRead(code, len))) return h;
        for (int i = 0; i < RG_N && k < 0; i++) if (!g_rcGame[i].have && kRcGame[i].kind == kind && rcFits(&kRcGame[i], s)) k = i;
        if (k < 0) { gcFree(s); return h; }
    } else if (!(s = gcRead(code, len)) || !rcFits(&kRcGame[k], s)) { gcFree(s); logf_("Recipes: %s not understood", kRcGame[k].name); return h; }
    if (InterlockedCompareExchange(&g_rcGame[k].have, 1, 0)) { gcFree(s); return kRcGame[k].hash; }
    g_rcGame[k].s = s; g_rcGame[k].hash = h;
    MemoryBarrier();
    g_rcGame[k].have = 2;
    if (h != kRcGame[k].hash) logf_("Recipes: %016llx is %s in a new version", (unsigned long long)h, kRcGame[k].name);
    if (g_rcWake) SetEvent(g_rcWake);
    return kRcGame[k].hash;
}

// ---------- making one ----------
typedef struct { ID3DInclude i; const GcShader *s; const char *own; int shift; } RcInclude;                          // own: folder of the recipe
static void *rcFile(const char *path, u32 *n) {
    FILE *f = fopen(path, "rb"); char *p = f ? malloc((1 << 20) + 1) : NULL; *n = p ? (u32)fread(p, 1, 1 << 20, f) : 0;
    if (f) fclose(f);
    if (p) p[*n] = 0;
    if (!*n) { free(p); return NULL; }
    return p;
}
static HRESULT STDMETHODCALLTYPE rcOpen(ID3DInclude *t, D3D_INCLUDE_TYPE type, const char *name, const void *from, const void **data, UINT *n) {
    RcInclude *r = (RcInclude *)t; (void)type; (void)from; *data = NULL;
    if (!strncmp(name, "game/", 5)) { GcText x = { 0 }; if (!gcWrite(&x, r->s, name + 5, &r->shift)) { free(x.p); return E_FAIL; } gcPut(&x, "\n"); *data = x.p; *n = (UINT)x.n; }
    else { char path[MAX_PATH + 100]; u32 k; if (strstr(name, "..") || strchr(name, ':')) return E_FAIL; snprintf(path, sizeof path, "%s\\%s", r->own, name); *data = rcFile(path, &k); *n = k; }
    return *data ? S_OK : E_FAIL;
}
static HRESULT STDMETHODCALLTYPE rcClose(ID3DInclude *t, const void *data) { (void)t; free((void *)data); return S_OK; }
static int rcSame(const GcSig *a, int n, const GcSig *b, int m, int all) {                                // every one of a lies where b has it (all: and the other way round)
    int left = 0;
    for (int i = 0; i < n; i++) {
        int ok = 0;
        for (int k = 0; k < m; k++) ok |= !_stricmp(a[i].name, b[k].name) && a[i].index == b[k].index && a[i].reg == b[k].reg && !(a[i].mask & ~b[k].mask) && (!all || (a[i].mask == b[k].mask && a[i].type == b[k].type));
        if (!ok) return 0;
        left += !!_stricmp(a[i].name, "SV_ClipDistance");
    }
    for (int k = 0; k < m; k++) left -= !!_stricmp(b[k].name, "SV_ClipDistance");
    return !all || !left;
}
static int rcMake(const RcItem *it, const GcShader *s, void **p, u32 *n) {      // 1: made or read, 0: not possible
    static HMODULE dll; static pD3DCompile compile; static pD3DPreprocess prep;
    static const ID3DIncludeVtbl vt = { rcOpen, rcClose };
    char path[MAX_PATH + 100], own[MAX_PATH + 100], file[MAX_PATH + 60], tmp[MAX_PATH + 100], d[3][24]; D3D_SHADER_MACRO m[4] = { 0 }; u32 len, head[8]; ID3DBlob *text = NULL, *code = NULL, *err = NULL;
    if (!dll) { char sys[MAX_PATH]; GetSystemDirectoryA(sys, sizeof sys - 32); strcat(sys, "\\d3dcompiler_47.dll"); if ((dll = LoadLibraryA(sys))) { compile = (pD3DCompile)(void *)GetProcAddress(dll, "D3DCompile"); prep = (pD3DPreprocess)(void *)GetProcAddress(dll, "D3DPreprocess"); } }
    if (!compile || !prep) { logf_("Recipes: no d3dcompiler_47.dll in Windows"); return 0; }
    snprintf(path, sizeof path, "%s\\recipes\\%s", g_dir, it->file); snprintf(own, sizeof own, "%s", path); *strrchr(own, '\\') = 0;
    char *src = rcFile(path, &len);
    if (!src) { logf_("Recipes: %s missing", path); return 0; }
    for (int i = 0; i < 3 && it->def[i]; i++) { snprintf(d[i], sizeof d[i], "%s", it->def[i]); char *e = strchr(d[i], '='); if (e) *e = 0; m[i].Name = d[i]; m[i].Definition = e ? e + 1 : "1"; }
    RcInclude inc = { { (ID3DIncludeVtbl *)&vt }, s, own, 0 };
    HRESULT r = prep(src, len, NULL, m, &inc.i, &text, &err);
    free(src);
    if (FAILED(r) || !text) { logf_("Recipes: %s: %.300s", it->name, err ? (char *)ID3D10Blob_GetBufferPointer(err) : "?"); if (err) ID3D10Blob_Release(err); if (text) ID3D10Blob_Release(text); return 0; }
    if (err) { ID3D10Blob_Release(err); err = NULL; }
    u64 key = rcHash(rcHash(1469598103934665603ull + RC_VERSION, it->profile, 6), "", 0), sum;
    for (const char *l = ID3D10Blob_GetBufferPointer(text), *end = l + ID3D10Blob_GetBufferSize(text), *e; l < end; l = e) {      // without the lines that only tell file names
        for (e = l; e < end && *e++ != '\n';) ;
        if (e - l < 5 || memcmp(l, "#line", 5)) key = rcHash(key, l, (size_t)(e - l));
    }
    snprintf(file, sizeof file, "%s\\made\\%s.bin", g_dir, it->name);
    FILE *f = fopen(file, "rb");                 // "MADE", version, key, sum of the code, its size (0: can't be made), 0
    if (f) {
        void *q = NULL; int ok = fread(head, 4, 8, f) == 8 && head[0] == 0x4544414d && !memcmp(head + 2, &key, 8) && head[6] < 1 << 20;
        if (ok && head[6]) { q = malloc(head[6]); ok = q && fread(q, 1, head[6], f) == head[6]; sum = ok ? rcHash(1469598103934665603ull, q, head[6]) : 0; ok = ok && !memcmp(head + 4, &sum, 8); }
        fclose(f);
        if (ok) { ID3D10Blob_Release(text); *p = q; *n = head[6]; return q != NULL; }
        free(q);
    }
    double t = now(); const char *no = NULL;
    r = compile(ID3D10Blob_GetBufferPointer(text), ID3D10Blob_GetBufferSize(text), it->name, NULL, NULL, "main", it->profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    ID3D10Blob_Release(text);
    if (FAILED(r) || !code) { no = "does not compile"; logf_("Recipes: %.600s", err ? (char *)ID3D10Blob_GetBufferPointer(err) : "?"); }
    else if (it->same) {
        GcShader *o = gcRead(ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code));
        if (!o) no = "not readable"; else if ((it->same & 1 && !rcSame(o->out, o->nOut, s->out, s->nOut, 1)) || (it->same & 2 && !rcSame(o->in, o->nIn, s->in, s->nIn, 0))) no = "inputs or outputs lie elsewhere";
        gcFree(o);
    }
    if (err) ID3D10Blob_Release(err);
    *n = no ? 0 : (u32)ID3D10Blob_GetBufferSize(code); *p = *n ? malloc(*n) : NULL;
    if (*p) memcpy(*p, ID3D10Blob_GetBufferPointer(code), *n);
    if (code) ID3D10Blob_Release(code);
    logf_("Recipes: %s %s, %.1f s", it->name, no ? no : "made", now() - t);
    snprintf(path, sizeof path, "%s\\made", g_dir); CreateDirectoryA(path, NULL);
    snprintf(tmp, sizeof tmp, "%s.%lx", file, GetCurrentProcessId());
    if ((f = fopen(tmp, "wb"))) {
        memset(head, 0, sizeof head); head[0] = 0x4544414d; head[1] = RC_VERSION; memcpy(head + 2, &key, 8); sum = rcHash(1469598103934665603ull, *p, *n); memcpy(head + 4, &sum, 8); head[6] = *n;
        int ok = fwrite(head, 4, 8, f) == 8 && (!*n || fwrite(*p, 1, *n, f) == *n); ok &= !fclose(f);
        if (!ok || !MoveFileExA(tmp, file, MOVEFILE_REPLACE_EXISTING)) DeleteFileA(tmp);
    }
    return *p != NULL;
}
static DWORD WINAPI rcThread(void *arg) {
    (void)arg;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        int did = 0;
        for (int i = 0; i < RI_N; i++) if (g_rcItem[i].state == 1 && g_rcGame[kRcItem[i].game].have == 2) {
            void *p = NULL; u32 n = 0; int ok = rcMake(&kRcItem[i], g_rcGame[kRcItem[i].game].s, &p, &n);
            g_rcItem[i].p = p; g_rcItem[i].n = n; did = 1;
            MemoryBarrier();
            g_rcItem[i].state = ok ? 2 : 3;
        }
        if (!did) WaitForSingleObject(g_rcWake, INFINITE);
    }
    return 0;
}
// The finished shader, NULL: not there (yet). Asking for it is what gets it made. Drawing thread.
static const void *rcGet(int item, u32 *n) {
    if (!g_rcItem[item].state) {
        g_rcItem[item].state = 1;
        if (!InterlockedExchange(&g_rcRuns, 1)) { g_rcWake = CreateEventA(NULL, FALSE, FALSE, NULL); HANDLE t = CreateThread(NULL, 8 << 20, rcThread, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL); if (t) CloseHandle(t); }
        SetEvent(g_rcWake);
    }
    if (g_rcItem[item].state != 2) return NULL;
    *n = g_rcItem[item].n;
    return g_rcItem[item].p;
}
// Once per frame: asks early for what the options need, so that it is there when the first stone comes into view.
static void rcFrame(void) {
    static int objects, reflect, stone; u32 n;
    if (g_obWant && !objects) { objects = 1; for (int i = RI_QUICK; i <= RI_PLACE; i++) rcGet(i, &n); }
    if (g_rfOn && !reflect) { reflect = 1; for (int i = 0; i < 5; i++) rcGet(RI_REFLECT_V + i, &n); }
    if (g_gemOn && !stone) { stone = 1; rcGet(RI_STONE, &n); }
}
