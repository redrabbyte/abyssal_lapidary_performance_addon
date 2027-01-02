// Core split (cpu_own_core_for_drawing=1). The drawing thread gets one real core for itself (both of its logical halves), all other threads of the game share the remaining ones,
// except those that compute gems (gems.h).
// Done with Windows' CPU sets: one call for the whole process, which also covers threads that start later, and one for the drawing thread. Can be switched at any time.
// Included by main.c before engine.h.
static int g_coreOn, g_coreState;                // g_coreWant: main.c; state 0: not looked up, 1: ready, -1: not available
static DWORD g_coreTid;                          // the drawing thread it was set for
static ULONG g_coreOwn[64], g_coreRest[64], g_coreOwnN, g_coreRestN;
static u64 g_coreOwnMask;                        // logical processors of the drawing core
typedef BOOL (WINAPI *CoreInfoFn)(PSYSTEM_CPU_SET_INFORMATION, ULONG, PULONG, HANDLE, ULONG);
typedef BOOL (WINAPI *CoreSetFn)(HANDLE, const ULONG *, ULONG);
static CoreSetFn g_coreProc, g_coreThread;
static void gemCores(void);                     // the threads that compute gems may still use all cores (gems.h)

static void coreFind(void) {
    HMODULE k = GetModuleHandleA("kernel32.dll");
    CoreInfoFn info = (CoreInfoFn)(void *)GetProcAddress(k, "GetSystemCpuSetInformation");
    static union { SYSTEM_CPU_SET_INFORMATION one; char raw[8192]; } b;
    ULONG n = 0, last = 0;
    g_coreState = -1;
    g_coreProc = (CoreSetFn)(void *)GetProcAddress(k, "SetProcessDefaultCpuSets");
    g_coreThread = (CoreSetFn)(void *)GetProcAddress(k, "SetThreadSelectedCpuSets");
    if (!info || !g_coreProc || !g_coreThread || !info(&b.one, sizeof b, &n, GetCurrentProcess(), 0)) { logf_("Core split: not available"); return; }
    for (ULONG o = 0; o < n; ) { const SYSTEM_CPU_SET_INFORMATION *c = (void *)(b.raw + o); if (!c->Size) break; if (c->CpuSet.CoreIndex > last) last = c->CpuSet.CoreIndex; o += c->Size; }
    for (ULONG o = 0; o < n; ) {                 // the last core: the first one also handles most of Windows' interrupts
        const SYSTEM_CPU_SET_INFORMATION *c = (void *)(b.raw + o); if (!c->Size) break; o += c->Size;
        if (c->CpuSet.CoreIndex == last) { if (g_coreOwnN < 64) g_coreOwn[g_coreOwnN++] = c->CpuSet.Id; if (c->CpuSet.LogicalProcessorIndex < 64) g_coreOwnMask |= 1ull << c->CpuSet.LogicalProcessorIndex; }
        else if (g_coreRestN < 64) g_coreRest[g_coreRestN++] = c->CpuSet.Id;
    }
    if (!g_coreOwnN || !g_coreRestN) { logf_("Core split: only one core"); return; }
    g_coreState = 1;
    logf_("Core split: ready, drawing thread on core %lu (logical processors %llx), %lu logical processors for the rest", last, (unsigned long long)g_coreOwnMask, g_coreRestN);
}
static void coreSet(int on) {                    // only on the drawing thread
    if (!g_coreState) coreFind();
    if (g_coreState != 1) return;
    DWORD t = GetCurrentThreadId();
    if (on == g_coreOn && (!on || t == g_coreTid)) return;
    if (g_coreTid && g_coreTid != t) { HANDLE h = OpenThread(THREAD_SET_LIMITED_INFORMATION, FALSE, g_coreTid); if (h) { g_coreThread(h, NULL, 0); CloseHandle(h); } }
    BOOL a = g_coreThread(GetCurrentThread(), on ? g_coreOwn : NULL, on ? g_coreOwnN : 0), b = g_coreProc(GetCurrentProcess(), on ? g_coreRest : NULL, on ? g_coreRestN : 0);
    if (!a || !b) { logf_("Core split: Windows refused (%lu)", GetLastError()); g_coreThread(GetCurrentThread(), NULL, 0); g_coreProc(GetCurrentProcess(), NULL, 0); g_coreState = -1; g_coreOn = 0; gemCores(); return; }
    g_coreOn = on; g_coreTid = on ? t : 0;
    gemCores();
}
