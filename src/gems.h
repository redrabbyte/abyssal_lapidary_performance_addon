// The threads of the game that compute the shapes of gems and ore ("Voxel Pool <n> Thread <m>"): a pool of two, made anew with every load. Included by main.c after engine.h.
// 1. With cpu_own_core_for_drawing=1 (cores.h) they would have to share the remaining cores with everything else. On a processor with two cores that made gems appear 1.5 times as slowly after
//    a load. So they may use all cores: they only run while there is something to compute. Windows tells every DLL about a new thread of the program; its name is looked at shortly after that.
// 2. cpu_more_gem_threads=1: larger pools, from the next load on. All pools are made in one function of the game, which takes at least 1 thread ("mov edx, 1"). That 1 becomes the wanted number, in
//    memory only, and only if the code around it is as expected. (voxel.pool.FallbackThreadCount can't do it: the game caps that at the number of logical processors minus 2.)
static struct {
    volatile LONG next, done, ring[256]; LONG seen;              // new threads, noted by DllMain
    struct { DWORD id; double until; } wait[256]; int waits;     // without a name so far
    double look;
    SRWLOCK lock; HANDLE h[32]; int n;                           // the gem threads
    volatile uint8_t *at; int least;                             // the number in the program
} GM = { .lock = SRWLOCK_INIT, .least = 1 };
static int g_coreGems = 1;                       // part 1 is on; the debug DLL can turn it off to compare

static void gemNewThread(void) {                 // on the new thread, while Windows holds the lock for loading DLLs: only note it
    LONG i = InterlockedIncrement(&GM.next) - 1;
    InterlockedExchange(&GM.ring[i & 255], (LONG)GetCurrentThreadId());
    InterlockedIncrement(&GM.done);
}
static void gemAllow(HANDLE h) {                 // with GM.lock
    ULONG all[128], n = 0;
    if (!g_coreThread) return;
    if (g_coreOn && g_coreGems) { for (ULONG i = 0; i < g_coreRestN; i++) all[n++] = g_coreRest[i]; for (ULONG i = 0; i < g_coreOwnN; i++) all[n++] = g_coreOwn[i]; }
    g_coreThread(h, n ? all : NULL, n);          // none: as for the whole program
}
static void gemCores(void) {                     // the core split was turned on or off
    AcquireSRWLockExclusive(&GM.lock);
    for (int i = 0; i < GM.n; i++) gemAllow(GM.h[i]);
    ReleaseSRWLockExclusive(&GM.lock);
}
static void gemAdd(HANDLE h) {
    AcquireSRWLockExclusive(&GM.lock);
    for (int i = 0; i < GM.n; ) { DWORD x = 0; if (GetExitCodeThread(GM.h[i], &x) && x == STILL_ACTIVE) { i++; continue; } CloseHandle(GM.h[i]); GM.h[i] = GM.h[--GM.n]; }
    if (GM.n < 32) { GM.h[GM.n++] = h; gemAllow(h); } else CloseHandle(h);
    ReleaseSRWLockExclusive(&GM.lock);
}
static void gemLook(void) {                      // on the watchdog thread, every few ms; nearly always there is nothing new
    static HRESULT (WINAPI *name)(HANDLE, PWSTR *);
    LONG done = GM.done;
    if (done == GM.seen && !GM.waits) return;
    double t = now();
    if (t < GM.look) return;
    GM.look = t + 0.03;
    if (!name) { name = (void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetThreadDescription"); if (!name) { GM.seen = done; return; } }      // Windows 10 before 1607
    if (done != GM.seen) for (int i = 0; i < 256; i++) { DWORD id = (DWORD)InterlockedExchange(&GM.ring[i], 0); if (id && GM.waits < 256) { GM.wait[GM.waits].id = id; GM.wait[GM.waits++].until = t + 3; } }
    GM.seen = done;
    for (int i = 0; i < GM.waits; ) {
        HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION | THREAD_SET_LIMITED_INFORMATION, FALSE, GM.wait[i].id);
        PWSTR w = NULL; int known = !h || GetProcessIdOfThread(h) != GetCurrentProcessId(), gem = 0;      // ended meanwhile
        if (!known && SUCCEEDED(name(h, &w)) && w) { known = *w != 0; gem = !wcsncmp(w, L"Voxel Pool ", 11); }
        if (gem) { logf_("Gem threads: %ls may use %s", w, g_coreOn && g_coreGems ? "all cores" : "what the whole game may use"); gemAdd(h); } else if (h) CloseHandle(h);
        if (w) LocalFree(w);
        if (known || t > GM.wait[i].until) GM.wait[i] = GM.wait[--GM.waits]; else i++;
    }
}

#define GEM_CODE 32
static char g_gemSays[90];                      // for the log, which starts later
static int gemIsCode(const uint8_t *c) { return c[0] == 0xba && c[1] == 1 && !c[2] && !c[3] && codePrint(PRINT, c, GEM_CODE) == 0xdf45466417e3669bull; }
static void gemFind(uint8_t *base, u32 build, u32 rva) {         // once, after enFind, before the game has changed anything
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    const uint8_t *c = NULL; int found = 0;
    if (!g_enText) return;
    if (nt->FileHeader.TimeDateStamp == build && EN_CODE(base + rva) && gemIsCode(base + rva)) { GM.at = base + rva + 1; return; }
    for (const uint8_t *p = g_enText, *end = g_enTextEnd - 256; p < end && (p = memchr(p, 0xba, (size_t)(end - p))); p++) if (gemIsCode(p)) { c = p; found++; }
    if (found == 1) { GM.at = (uint8_t *)c + 1; snprintf(g_gemSays, sizeof g_gemSays, "cpu_more_gem_threads_address for this version: %lx, %x", nt->FileHeader.TimeDateStamp, (u32)(c - base)); }
    else snprintf(g_gemSays, sizeof g_gemSays, "their number can't be changed, code not found (%d)", found);
}
static int gemLeast(int n) {                     // for the pools made from now on. A single byte, so a thread that runs here meanwhile sees the old number or the new one
    DWORD old;
    if (!GM.at) return 0;
    if (n == GM.least) return 1;
    if (!VirtualProtect((void *)GM.at, 1, PAGE_EXECUTE_READWRITE, &old)) return 0;
    *GM.at = (uint8_t)n; GM.least = n;
    VirtualProtect((void *)GM.at, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)GM.at, 1);
    logf_("Gem threads: at least %d from the next load on", n);
    return 1;
}
static void gemSettle(void) {
    SYSTEM_INFO s; GetSystemInfo(&s);
    int n = g_gemMore ? g_gemCount : 1;
    if (!g_gemHeld) gemLeast(n > (int)s.dwNumberOfProcessors ? (int)s.dwNumberOfProcessors : n);
}
static int gemTest(int cores, int threads) { g_gemHeld = 1; if (cores != g_coreGems) { g_coreGems = cores; gemCores(); } return gemLeast(threads); }      // for the debug DLL: compares
