// cpu_remember_windows_version=1: the Intel driver asks Windows for its version (VerifyVersionInfoW) every time it needs memory for a settings buffer or a marker. Windows
// answers with a slow system call each time: 0.44-0.72 ms per frame on the drawing thread. The answer can't change while the game
// runs, so it is kept after the first time. Only the driver's own list of Windows functions is changed, in memory; other questions than for version numbers
// (edition, installed parts) are always passed on. Graphics drivers are recognised by OpenAdapter10_2, which all of them have; one that never asks isn't touched. Included by main.c.
typedef BOOL (WINAPI *VvFn)(LPOSVERSIONINFOEXW, DWORD, DWORDLONG);
#define VV_PLAIN (VER_MAJORVERSION | VER_MINORVERSION | VER_BUILDNUMBER | VER_PLATFORMID | VER_SERVICEPACKMAJOR | VER_SERVICEPACKMINOR)
typedef struct { DWORD mask, v[6]; DWORDLONG cond; BOOL yes; DWORD err; } VvAnswer;
static VvFn g_vvReal;
static VvAnswer g_vv[32];
static volatile LONG g_vvN;
static SRWLOCK g_vvLock = SRWLOCK_INIT;
static u64 g_vvAsked;                            // since the last log line; only roughly right with several threads
static VvAnswer vvKey(const OSVERSIONINFOEXW *o, DWORD mask, DWORDLONG cond) {   // what isn't asked for may be anything in there
    VvAnswer k = { .mask = mask, .cond = cond };
    if (mask & VER_MAJORVERSION) k.v[0] = o->dwMajorVersion;
    if (mask & VER_MINORVERSION) k.v[1] = o->dwMinorVersion;
    if (mask & VER_BUILDNUMBER) k.v[2] = o->dwBuildNumber;
    if (mask & VER_PLATFORMID) k.v[3] = o->dwPlatformId;
    if (mask & VER_SERVICEPACKMAJOR) k.v[4] = o->wServicePackMajor;
    if (mask & VER_SERVICEPACKMINOR) k.v[5] = o->wServicePackMinor;
    return k;
}
static BOOL WINAPI vvQuick(LPOSVERSIONINFOEXW o, DWORD mask, DWORDLONG cond) {
    if (!g_vvOn || !o || !mask || (mask & ~(DWORD)VV_PLAIN) || o->dwOSVersionInfoSize != sizeof *o) return g_vvReal(o, mask, cond);
    g_vvAsked++;
    VvAnswer k = vvKey(o, mask, cond);
    LONG n = g_vvN;
    for (LONG i = 0; i < n; i++) if (g_vv[i].mask == mask && g_vv[i].cond == cond && !memcmp(g_vv[i].v, k.v, sizeof k.v)) { if (!g_vv[i].yes) SetLastError(g_vv[i].err); return g_vv[i].yes; }
    DWORD was = GetLastError();
    k.yes = g_vvReal(o, mask, cond);
    k.err = GetLastError();
    if (k.yes || k.err == ERROR_OLD_WIN_VERSION) {   // a real answer, not a complaint about the question
        AcquireSRWLockExclusive(&g_vvLock);
        if (g_vvN < 32) { g_vv[g_vvN] = k; MemoryBarrier(); g_vvN++; }
        ReleaseSRWLockExclusive(&g_vvLock);
    }
    if (k.yes) SetLastError(was);
    return k.yes;
}
static int vvPatch(HMODULE m) {
    char *b = (char *)m;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    int n = 0;
    if (!dir.VirtualAddress) return 0;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(b + dir.VirtualAddress); d->Name; d++) {
        if (!d->OriginalFirstThunk) continue;
        IMAGE_THUNK_DATA64 *name = (IMAGE_THUNK_DATA64 *)(b + d->OriginalFirstThunk), *to = (IMAGE_THUNK_DATA64 *)(b + d->FirstThunk);
        for (; name->u1.AddressOfData; name++, to++) {
            if (IMAGE_SNAP_BY_ORDINAL64(name->u1.Ordinal) || strcmp((char *)((IMAGE_IMPORT_BY_NAME *)(b + name->u1.AddressOfData))->Name, "VerifyVersionInfoW")) continue;
            void *volatile *at = (void *volatile *)&to->u1.Function;
            if (*at == (void *)vvQuick) { n++; continue; }
            if (g_vvReal && *at != (void *)g_vvReal) continue;       // somebody else's: left alone
            DWORD old;
            g_vvReal = (VvFn)*at;
            if (!VirtualProtect((void *)at, sizeof *at, PAGE_READWRITE, &old)) continue;
            InterlockedExchangePointer(at, (void *)vvQuick);
            VirtualProtect((void *)at, sizeof *at, old, &old);
            n++;
        }
    }
    return n;
}
static void vvSetup(void) {                      // after a device was made: the driver is loaded then
    if (!g_vvWant) return;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    MODULEENTRY32 e = { .dwSize = sizeof e };
    int n = 0;
    if (s == INVALID_HANDLE_VALUE) return;
    for (BOOL ok = Module32First(s, &e); ok; ok = Module32Next(s, &e)) {
        if (!GetProcAddress(e.hModule, "OpenAdapter10_2")) continue;
        int k = vvPatch(e.hModule);
        logf_("Quick answer for the Windows version: %s %s", e.szModule, k ? "asks through the add-on now" : "never asks");
        n += k;
    }
    CloseHandle(s);
    if (n) { HMODULE me; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)(void *)vvQuick, &me); }   // the driver may ask until the very end
}
