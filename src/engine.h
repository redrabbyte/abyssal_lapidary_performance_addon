// engine_ options: settings of Unreal itself (console variables such as r.BloomQuality), changed through the engine's own functions while the game runs. No Engine.ini is needed.
// The engine remembers for each variable who set which value, and the highest rank counts. The game's menu has rank 2, Engine.ini 5; the add-on uses 8. So an option that is on wins,
// what the game sets meanwhile is remembered below it, and turning the option off brings back just that.
// Skipping hidden objects is something the game itself turns off, and it isn't known with which rank: there ours goes as high as the game's, whose value is put back when the option is turned off.
// The functions are found by their code, not only by address, so this normally survives an update of the game. If anything looks different, nothing is called.

// Fingerprint of a piece of code, so that no code of the game has to be kept here to compare with.
#define PRINT 1469598103934665603ull
static u64 codePrint(u64 h, const uint8_t *c, size_t n) { while (n--) h = (h ^ *c++) * 1099511628211ull; return h; }

static int readable(const void *p, size_t n) {
    MEMORY_BASIC_INFORMATION m;
    if (!p || ((uintptr_t)p & 3) || !VirtualQuery(p, &m, sizeof m) || m.State != MEM_COMMIT || (m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return 0;
    return (const char *)p + n <= (const char *)m.BaseAddress + m.RegionSize;
}

#define EN_RANK 0x08000000u
// set: our value is in the engine, with this rank. own: the game's value with the same rank, when that isn't EN_RANK (only EN_HIDDEN)
static struct { const wchar_t *name; void *var; int set, value, beaten; u32 rank; float own; } g_en[EN_N] = {
    [EN_MODELS] = { L"r.StaticMeshLODDistanceScale", 0, 0, 0, 0 }, [EN_NIS] = { L"r.NIS.Enable", 0, 0, 0, 0 }, [EN_AA] = { L"r.AntiAliasingMethod", 0, 0, 0, 0 },
    [EN_BLOOM] = { L"r.BloomQuality", 0, 0, 0, 0 }, [EN_CLOUDS] = { L"r.VolumetricCloud", 0, 0, 0, 0 }, [EN_CONTACT] = { L"r.ContactShadows", 0, 0, 0, 0 }, [EN_DFAO] = { L"r.DistanceFieldAO", 0, 0, 0, 0 },
    [EN_REFLECTION] = { L"r.ReflectionMethod", 0, 0, 0, 0 }, [EN_BLUR] = { L"Slate.AllowBackgroundBlurWidgets", 0, 0, 0, 0 }, [EN_TIMING] = { L"voxel.TimingTest.Enabled", 0, 0, 0, 0 },
    [EN_HIDDEN] = { L"r.AllowOcclusionQueries", 0, 0, 0, 0 } };
// Effects that need the picture of movements or the depth pyramid. While one of them is on, whoever turned it on, pass_skip_motion_picture and pass_skip_depth_pyramid do nothing.
static struct { const wchar_t *name; void *var; } g_enNeeds[] = { { L"r.AntiAliasingMethod", 0 }, { L"r.MotionBlurQuality", 0 }, { L"r.SSR.Quality", 0 }, { L"r.AmbientOcclusionLevels", 0 }, { L"r.DistanceFieldAO", 0 },
    { L"r.Lumen.DiffuseIndirect.Allow", 0 }, { L"r.Lumen.Reflections.Allow", 0 }, { L"r.VolumetricFog", 0 } };
enum { EN_NEEDS = sizeof g_enNeeds / sizeof *g_enNeeds };
static DWORD g_enThread;                         // the game's main thread: only there may variables be changed
static volatile LONG g_enAsked; static HHOOK g_enHook;
static char g_enSays[80]; static int g_enAgain;

typedef struct { u32 rank, tag[2]; } EnSetBy;
#define EN_VT(o, at) ((*(uint8_t ***)(o))[(at) / 8])
static u32 enFlags(void *v) { return ((u32 (*)(void *))EN_VT(v, 0x18))(v); }
static float enValue(void *v) { return ((float (*)(void *))EN_VT(v, 0xd0))(v); }
static u32 enRank(void *v) { return enFlags(v) & 0xff000000u; }
static void enSet(void *v, float f, u32 rank) { wchar_t t[24]; EnSetBy by = { rank, { 0, 0 } }; _snwprintf(t, 24, L"%g", f); t[23] = 0; ((void (*)(void *, const wchar_t *, const EnSetBy *))EN_VT(v, 0xb0))(v, t, &by); }
static void enUnset(void *v) { ((void (*)(void *, u32, u64))EN_VT(v, 0xb8))(v, EN_RANK, 0); }

// Is this the function that makes the engine's list of variables? Only fingerprints of the code are kept here. Where its addresses stand (7-10, 14-17, 0x3b) differs from version to version and is left out.
static int enIsCode(const uint8_t *c) {
    u64 first; memcpy(&first, c, 8);
    if ((u32)((first << 8) * 0x9e3779b97f4a7c15ull >> 32) != 0x3bc94495u) return 0;        // quick, for the search
    return codePrint(codePrint(codePrint(codePrint(PRINT, c, 7), c + 11, 3), c + 18, 10), c + 0x38, 3) == 0x6313619db2e1b6f5ull;
}
static int enHas(const uint8_t *f, u64 print, size_t n, size_t within) { for (size_t i = 0; i + n <= within; i++) if (codePrint(PRINT, f + i, n) == print) return 1; return 0; }
static const uint8_t *enRel(const uint8_t *at, const uint8_t *next) { int r; memcpy(&r, at, 4); return next + r; }

static uint8_t *g_enText, *g_enTextEnd, *g_enImage, *g_enImageEnd;
#define EN_CODE(p) ((uint8_t *)(p) >= g_enText && (uint8_t *)(p) < g_enTextEnd - 256)
#define EN_IMAGE(p) ((uint8_t *)(p) >= g_enImage && (uint8_t *)(p) < g_enImageEnd - 0x140)
static int enIsVar(void *v) {                    // its functions are what we take them for
    void **t = readable(v, 0x50) ? *(void ***)v : NULL;
    if (!t || !EN_IMAGE(t)) return 0;
    uint8_t *flags = t[0x18 / 8], *value = t[0xd0 / 8], *set = t[0xb0 / 8], *unset = t[0xb8 / 8];
    return EN_CODE(flags) && EN_CODE(value) && EN_CODE(set) && EN_CODE(unset) && enHas(flags, 0x86998aa05971b08eull, 4, 4)
        && enHas(set, 0x17818e141107bb7full, 4, 48)              // it reads the structure above
        && enHas(unset, 0x38c570a9bb07c137ull, 7, 64) && enHas(value, 0xe7f803a4c285cd97ull, 6, 6);
}
static DWORD mainThread(void) {                  // the oldest one
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 e = { .dwSize = sizeof e };
    u64 first = ~0ull; DWORD id = 0;
    if (s == INVALID_HANDLE_VALUE) return 0;
    for (BOOL k = Thread32First(s, &e); k; k = Thread32Next(s, &e)) {
        FILETIME made, x, y, z;
        HANDLE t = e.th32OwnerProcessID == GetCurrentProcessId() ? OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, e.th32ThreadID) : NULL;
        if (!t) continue;
        if (GetThreadTimes(t, &made, &x, &y, &z)) { u64 m = (u64)made.dwHighDateTime << 32 | made.dwLowDateTime; if (m < first) { first = m; id = e.th32ThreadID; } }
        CloseHandle(t);
    }
    CloseHandle(s);
    return id;
}
static int enFind(uint8_t *base) {               // once, at the start; returns how many of the variables are there
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);
    const uint8_t *c = NULL; int n = 0;
    while (n < nt->FileHeader.NumberOfSections && !(s[n].Characteristics & IMAGE_SCN_MEM_EXECUTE)) n++;
    if (n == nt->FileHeader.NumberOfSections || s[n].Misc.VirtualSize < 1024) return 0;
    g_enText = base + s[n].VirtualAddress; g_enTextEnd = g_enText + s[n].Misc.VirtualSize;
    g_enImage = base; g_enImageEnd = base + nt->OptionalHeader.SizeOfImage;
    if (nt->FileHeader.TimeDateStamp == g_enBuild && EN_CODE(base + g_enCode) && enIsCode(base + g_enCode)) c = base + g_enCode;
    else {                                       // another version of the game: look through its code
        int found = 0;
        for (const uint8_t *p = g_enText; p < g_enTextEnd - 256; p += 16) if (enIsCode(p)) { c = p; found++; }
        if (found != 1) { snprintf(g_enSays, sizeof g_enSays, "not available, functions not found (%d)", found); return 0; }
        snprintf(g_enSays, sizeof g_enSays, "engine_address for this version: %lx, %x", nt->FileHeader.TimeDateStamp, (u32)(c - base));
    }
    void *const *list = (void *const *)enRel(c + 7, c + 12);
    void *table = (void *)enRel(c + 0x3b, c + 0x3f);
    if (!EN_IMAGE(list) || !EN_IMAGE(table) || !readable(*list, 0x1f0) || **(void ***)list != table) { snprintf(g_enSays, sizeof g_enSays, "not available, no list of variables"); return 0; }
    uint8_t *find = EN_VT(*list, 0xc0);
    if (!EN_CODE(find) || !enHas(find, 0x244c44027507f8beull, 15, 15)) { snprintf(g_enSays, sizeof g_enSays, "not available, functions are different"); return 0; }
    n = 0;
    for (int i = 0; i < EN_N; i++) {
        void *v = ((void *(*)(void *, const wchar_t *, int))find)(*list, g_en[i].name, 1);
        if (v && enIsVar(v)) { g_en[i].var = v; n++; }
    }
    for (int i = 0; i < EN_NEEDS; i++) {
        void *v = ((void *(*)(void *, const wchar_t *, int))find)(*list, g_enNeeds[i].name, 1);
        if (v && enIsVar(v)) g_enNeeds[i].var = v;
    }
    return n;
}
static int enGoal(int i) { return i == EN_MODELS ? g_enScale : i == EN_HIDDEN; }
// The game's settings page writes with whatever rank the value has at that moment. While ours is in, that is our rank: it replaces ours, and would be lost together with ours later.
static int enTaken(int i) { return g_en[i].set && enRank(g_en[i].var) == g_en[i].rank && enValue(g_en[i].var) != (float)g_en[i].value; }
static int enBeaten(int i) { return i == EN_HIDDEN && g_enOn[i] && g_en[i].set && enRank(g_en[i].var) > g_en[i].rank; }     // by a higher rank, and we follow
static int enOpen(int i) { return g_en[i].var && (enTaken(i) || enBeaten(i) || (g_enOn[i] ? !g_en[i].set || g_en[i].value != enGoal(i) : g_en[i].set)); }     // something to do
// Takes ours out. With a rank of the game it has replaced the game's value, so that one goes back in its place.
static void enOut(int i) {
    if (g_en[i].rank == EN_RANK) enUnset(g_en[i].var); else enSet(g_en[i].var, g_en[i].own, g_en[i].rank);
    g_en[i].set = 0;
}
static void enIn(int i) {
    u32 r = enRank(g_en[i].var);
    g_en[i].rank = EN_RANK;
    if (i == EN_HIDDEN && r > EN_RANK) { g_en[i].rank = r; g_en[i].own = enValue(g_en[i].var); }
    g_en[i].value = enGoal(i); enSet(g_en[i].var, (float)g_en[i].value, g_en[i].rank); g_en[i].set = 1;
}
static void enApply(void) {                      // on the game's main thread
    for (int i = 0; i < EN_N; i++) {
        void *v = g_en[i].var;
        if (!enOpen(i)) continue;
        float was = enValue(v);
        int again = i == EN_HIDDEN && g_en[i].set && g_enOn[i];     // the game has set it once more
        if (enTaken(i) && g_en[i].rank != EN_RANK) { g_en[i].own = was; g_en[i].set = 0; }    // the game's new value is in the place of ours
        else if (enTaken(i)) {                   // put the game's value where it would be without us, then ours on top again
            enUnset(v); g_en[i].set = 0;
            u32 below = enRank(v);
            enSet(v, was, below ? below : 0x01000000u);
            logf_("Engine: the game has set %ls to %g, kept for when ours is off", g_en[i].name, was);
            if (!g_enOn[i]) continue;
        }
        if (enBeaten(i)) enOut(i);
        if (g_enOn[i]) { if (g_en[i].set && g_en[i].rank != EN_RANK) enOut(i); enIn(i); } else if (g_en[i].set) enOut(i);
        g_en[i].beaten = 0;
        if (again && ++g_enAgain > 5) continue;      // enough about that in the log
        logf_("Engine: %ls %g -> %g, %s", g_en[i].name, was, enValue(v), !g_en[i].set ? "the game's own" : g_en[i].rank == EN_RANK ? "ours" : "ours, with the high rank of the game's own");
    }
}
static LRESULT CALLBACK enMessage(int code, WPARAM w, LPARAM l) {     // the main thread fetches a message: the engine is between two steps of its own
    static int inside;
    if (code == HC_ACTION && w == PM_REMOVE && !inside && InterlockedExchange(&g_enAsked, 0)) {
        HHOOK h = g_enHook;
        inside = 1; enApply(); inside = 0;
        g_enHook = NULL;
        UnhookWindowsHookEx(h);
        return 0;
    }
    return CallNextHookEx(NULL, code, w, l);
}
// After every frame.
static void enLook(void) {
    int by = -1;
    for (int i = 0; i < EN_NEEDS && by < 0; i++) if (g_enNeeds[i].var) {
        float f = enValue(g_enNeeds[i].var);
        if (i ? f != 0 : f == 2 || f == 4) by = i;          // anti-aliasing: only 2 and 4 compare with earlier frames
    }
    if ((by >= 0) != g_enBusy) { if (by >= 0) logf_("Engine: %ls is on, so movements and depth pyramid are needed", g_enNeeds[by].name); else logf_("Engine: movements and depth pyramid aren't needed"); }
    g_enBusy = by >= 0;
    for (int i = 0; i < EN_N; i++) if (g_en[i].var && (enTaken(i) || enBeaten(i))) { enWish(); break; }
}
// After every change of the options, and every few seconds.
static void enWish(void) {
    int open = 0;
    for (int i = 0; i < EN_N; i++) {
        open |= enOpen(i);
        if (D.log && i != EN_HIDDEN && g_en[i].set && !g_en[i].beaten && enRank(g_en[i].var) > EN_RANK) { g_en[i].beaten = 1; logf_("Engine: the game insists on its own %ls, %g", g_en[i].name, enValue(g_en[i].var)); }
    }
    if (!open || !g_enThread) return;
    if (GetCurrentThreadId() == g_enThread) { enApply(); return; }
    if (!g_enHook) { g_enAsked = 0; MemoryBarrier(); g_enHook = SetWindowsHookExA(WH_GETMESSAGE, enMessage, NULL, g_enThread); if (!g_enHook) return; }
    InterlockedExchange(&g_enAsked, 1);
    PostThreadMessageA(g_enThread, WM_NULL, 0, 0);          // so that there is one; if it gets lost, the next call sends another
}
// On the drawing thread, every few seconds: the engine may have set its values again, and another thread may be drawing now.
static void settle(void) {
    if (g_coreWant) coreSet(g_coreUse);
    gemSettle();
    enWish();
}
