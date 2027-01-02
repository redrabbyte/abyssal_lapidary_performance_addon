// The settings file: read when the game starts, and again whenever it has changed (looked at every settings_reload_seconds, on a thread of its own). What is new is
// taken over between two frames, on the drawing thread. Included by main.c.
// Options that need to know what the game wrote earlier (Want in the table g_opt) note it from the start, also while they are off, or they could not be turned on later.
// With settings_reload_seconds=0 the file is read only once, and options that are off cost nothing.
typedef struct { FILETIME t; DWORD size; int there; } Stamp;
typedef struct {                                 // everything the file says; compared as a whole, so it starts as zeros
    int option[OPTS];
    int monitor, every, stallMs, guard, fineTransparent;
    int capEvery, capSizes, capSize[CAPS], fxCount, restSkips;
    u64 fx[16], restSkip[DUSTMAX];
    int bxWant, bxEvery, bxWait, mgMin, rfSpecial, pbInPlace, toggleSecs, reloadSecs, enScale, gemCount;
} Values;
typedef struct { u64 light, bxVs, restPs[RESTMAX], mgPs[MG_PS]; u32 en[2], gem[2]; int restCount, mgCount; } StartValues;     // places in the game: only used from the start
typedef struct {
    Values v; StartValues s;
    u64 skip[64]; int skips;                     // shaders that are never used
    LONG caught;                                 // how many the safety catch had found when this was read
    char file[MAX_PATH + 32], outside[MAX_PATH]; // the file that counts; what settings_file says
    const char *say;                             // for the log: what became of settings_file
    Stamp at[2];                                 // both files as they were read
} Settings;
static char g_own[MAX_PATH + 32], g_read[MAX_PATH + 32];     // the file in the game folder; the file being read
static Values g_values; static StartValues g_startValues;    // in use
static Settings *volatile g_newSettings;         // read, but not in use yet

static char g_lastOutside[MAX_PATH]; static Stamp g_lastAt[2]; static int g_lastUsed;      // as of the last reading; only one thread at a time

static int cfg(const char *key, int otherwise) { return (int)GetPrivateProfileIntA(INI, key, otherwise, g_read); }
static void cfgText(const char *key, const char *otherwise, char *to, size_t n) { GetPrivateProfileStringA(INI, key, otherwise, to, (DWORD)n, g_read); }
#include "versions.h"
static int hexList(const char *key, const char *otherwise, u64 *to, int n, int max) {
    char buf[1024], *at = NULL;
    cfgText(key, otherwise, buf, sizeof buf);
    for (char *t = strtok_s(buf, ", ", &at); t && n < max; t = strtok_s(NULL, ", ", &at)) to[n++] = strtoull(t, NULL, 16);
    return n;
}
static Stamp stampOf(const char *path) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    Stamp s = { 0 };
    if (*path && GetFileAttributesExA(path, GetFileExInfoStandard, &a) && !(a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) { s.t = a.ftLastWriteTime; s.size = a.nFileSizeLow; s.there = 1; }
    return s;
}
static int beingWritten(const char *path) {      // another program has it open for writing, or lets nobody read it
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;
    CloseHandle(h);
    return 0;
}
static int hasSettings(const char *path) { char some[256]; return GetPrivateProfileSectionA(INI, some, sizeof some, path) > 0; }

// settings_file: the settings are in another file. It is used when it exists and has a [perf_addon] section; else those in the game folder count.
static void outsideFile(Settings *s) {
    char name[MAX_PATH], full[MAX_PATH];
    cfgText("settings_file", "", name, sizeof name);
    if (!*name) return;
    DWORD n = ExpandEnvironmentStringsA(name, full, sizeof full);
    if (n && n <= sizeof full) n = GetFullPathNameA(full, sizeof s->outside, s->outside, NULL); else n = 0;   // a name alone would be looked for in the Windows folder
    if (!n || n >= sizeof s->outside) { *s->outside = 0; s->say = "settings_file: too long, not used"; return; }
    s->at[1] = stampOf(s->outside);
    if (!s->at[1].there) s->say = "settings_file: not found, not used";
    else if (!hasSettings(s->outside)) s->say = "settings_file: no [perf_addon] in it, not used";
    else { s->say = "settings_file: in use"; snprintf(s->file, sizeof s->file, "%s", s->outside); }
}
static void settingsRead(Settings *s) {          // s: all zeros
    char buf[1024], *at = NULL;
    Values *v = &s->v;
    s->caught = g_caughts;
    s->at[0] = stampOf(g_own);
    snprintf(g_read, sizeof g_read, "%s", g_own); snprintf(s->file, sizeof s->file, "%s", g_own);
    outsideFile(s);
    snprintf(g_read, sizeof g_read, "%s", s->file);
    for (int i = 0; i < OPTS; i++) v->option[i] = cfg(g_opt[i].key, g_opt[i].otherwise);
    int hidden = optionAt(&g_enOn[EN_HIDDEN]);
    v->option[hidden] = cfg(g_opt[hidden].key, cfg("hidden_skip_objects", 0));       // its name in older settings files

    // Freeze protection
    v->monitor = cfg("freeze_monitor", 1);       // 0: no freeze markers, so no safety catch either
    v->every = cfg("freeze_monitor_jobs_per_portion", 200); if (v->every < 1) v->every = 1;
    v->stallMs = cfg("freeze_monitor_stuck_after_ms", 1500);
    v->guard = cfg("freeze_auto_block", 1);
    v->fineTransparent = cfg("freeze_monitor_transparent", 0);
    s->skips = cfg("freeze_block_particles", 1) ? hexList("freeze_block_particles_shaders", "", s->skip, 0, 32) : 0;    // effects that froze the chip
    s->skips = hexList("freeze_auto_block_shaders", "", s->skip, s->skips, 48);       // turned off by the safety catch in earlier sessions
    s->skips = withVersions(s->skip, s->skips, 60);

    // Numbers that belong to options
    v->capEvery = cfg("visual_second_view_every_nth_frame", 1);
    cfgText("visual_second_view_sizes", "1024", buf, sizeof buf);
    for (char *t = strtok_s(buf, ", ", &at); t && v->capSizes < CAPS; t = strtok_s(NULL, ", ", &at)) v->capSize[v->capSizes++] = atoi(t);
    v->fxCount = hexList("visual_hide_smoke_shaders", "", v->fx, 0, 16);
    v->restSkips = withVersions(v->restSkip, hexList("visual_hide_dust_shaders", "", v->restSkip, 0, DUSTMAX), DUSTMAX);
    v->bxWant = cfg("hidden_fewer_tests_group_size", 0);            // that many boxes in one test, 0: one by one
    v->bxEvery = cfg("hidden_fewer_tests_every_nth_frame", 1); if (v->bxEvery > 60) v->bxEvery = 60;     // visible boxes are tested only in every Nth frame, 1: in every one
    v->bxWait = cfg("hidden_fewer_tests_wait", 3);                  // only boxes with the same answer so many times in a row
    v->mgMin = cfg("model_merge_equal_stones_min", 8);
    v->rfSpecial = cfg("light_quick_reflections_special", 0);       // for the test program: as if special surfaces were always in view
    v->pbInPlace = cfg("cpu_reuse_settings_buffers_in_place", 0);   // 0: the driver renames the buffers, 1: they are written in place
    v->toggleSecs = cfg("toggle_seconds", 5); if (v->toggleSecs < 1) v->toggleSecs = 1;
    v->reloadSecs = cfg("settings_reload_seconds", 5); if (v->reloadSecs < 0) v->reloadSecs = 0;

    v->enScale = cfg("engine_simpler_models_scale", 8); if (v->enScale < 1 || v->enScale > 20) v->enScale = 8;
    v->gemCount = cfg("cpu_more_gem_threads_count", 4); if (v->gemCount < 2 || v->gemCount > 16) v->gemCount = 4;

    // Places in the game
    hexList("light_all_in_one_pass_shader", "", &s->s.light, 0, 1);
    hexList("hidden_fewer_tests_shader", "82572c6e1b955e09", &s->s.bxVs, 0, 1);
    s->s.restCount = hexList("shader_quick_outline_shaders", "", s->s.restPs, 0, RESTMAX);
    s->s.mgCount = hexList("model_merge_equal_stones_shaders", "", s->s.mgPs, 0, MG_PS);
    cfgText("engine_address", "", buf, sizeof buf);                 // build, function that makes the engine's list of variables (hex)
    if (sscanf(buf, "%x , %x", &s->s.en[0], &s->s.en[1]) != 2) s->s.en[0] = 0;
    cfgText("cpu_more_gem_threads_address", "2f99cbcf, 4b472c4", buf, sizeof buf);   // build, place of the number of threads (hex)
    if (sscanf(buf, "%x , %x", &s->s.gem[0], &s->s.gem[1]) != 2) s->s.gem[0] = 0;
}

static int optionPossible(int i, const Values *v) {
    const int *now_ = g_opt[i].now;
    if (now_ == &g_capEvery) return v->capEvery > 1;
    if (now_ == &g_xOn[XO_SPEC]) return g_specThere;                // shader_short_materials needs its list and the shaders in it (spec.h)
    if (now_ == &g_bxOn) return v->bxWant > 1 || v->bxEvery > 1;
    if (now_ == &g_lightOn) return g_light != 0;
    if (now_ == &g_mgOn) return v->option[optionAt(&g_obOn)] != 0;
    if (now_ >= g_enOn && now_ < g_enOn + EN_N) return g_en[now_ - g_enOn].var != NULL;    // the engine has this variable (engine.h)
    return 1;
}
// The shaders that are never used. What the safety catch has found since the file was read, or could not write into it, stays. Returns whether the list is another one.
static int skipsUse(const Settings *s) {
    u64 was[64]; int n = (int)g_skipCount, same;
    memcpy(was, g_skip, sizeof was);
    int m = s->skips;
    g_skipCount = 0; MemoryBarrier();
    memcpy(g_skip, s->skip, sizeof g_skip);
    for (LONG c = 0; c < g_caughts; c++) if (c >= s->caught || !g_caught[c].saved) {
        int have = 0;
        for (int i = 0; i < m; i++) have |= g_skip[i] == g_caught[c].hash;
        if (!have && m < 64) g_skip[m++] = g_caught[c].hash;
    }
    MemoryBarrier(); g_skipCount = m;
    same = n == m;
    for (int i = 0; i < n && same; i++) { int have = 0; for (int k = 0; k < m; k++) have |= was[i] == g_skip[k]; same = have; }
    return !same;
}
// Takes them over: at the start, later on the drawing thread between two frames.
static void settingsUse(const Settings *s, int first) {
    const Values *v = &s->v;
    int live = g_live, on = g_monitor && !v->monitor && !first && g_fence && g_ctx4, place = v->pbInPlace != g_pbInPlace || v->monitor != g_monitor;
    if (on) sendMarker();                        // the last one: buffers wait for it before they are used again
    EnterCriticalSection(&g_stateLock);          // the watchdog reads and adds to these
    snprintf(g_ini, sizeof g_ini, "%s", s->file);
    int other = skipsUse(s);
    g_monitor = v->monitor; g_stallMs = v->stallMs; g_guard = v->guard;
    LeaveCriticalSection(&g_stateLock);
    g_every = v->every; g_fineTransparent = v->fineTransparent;
    g_capSizes = v->capSizes; memcpy(g_capSize, v->capSize, sizeof g_capSize);
    g_fxCount = v->fxCount; memcpy(g_fx, v->fx, sizeof g_fx);
    g_restSkips = v->restSkips; memcpy(g_restSkip, v->restSkip, sizeof g_restSkip);
    g_bxWant = v->bxWant; g_bxEvery = v->bxEvery; g_bxWait = v->bxWait;
    g_mgMin = v->mgMin; g_rfSpecial = v->rfSpecial; g_pbInPlace = v->pbInPlace;
    g_toggleSecs = v->toggleSecs; g_reloadSecs = v->reloadSecs;
    g_enScale = v->enScale; g_gemCount = v->gemCount;
    if (place && !first) poolPlace();
    int vv = g_vvWant;
    g_toggles = 0;
    for (int i = 0; i < OPTS; i++) if (v->option[i] == 2 && optionPossible(i, v)) g_toggles++;
    if (!g_toggles) g_toggleOn = 1;
    for (int i = 0; i < OPTS; i++) {
        int can = optionPossible(i, v), x = v->option[i];
        if (!first && x != g_values.option[i]) logf_("Settings: %s %d -> %d", g_opt[i].key, g_values.option[i], x);
        if (g_opt[i].now == &g_capEvery) g_opt[i].on = can ? v->capEvery : 1;
        g_opt[i].used = can && x;
        g_opt[i].toggles = g_opt[i].used && x == 2;
        *g_opt[i].now = g_opt[i].used && (x != 2 || g_toggleOn) ? g_opt[i].on : g_opt[i].off;
        if (g_opt[i].want && (g_opt[i].used || (live && !g_opt[i].late && (can || g_opt[i].now != &g_xOn[XO_SPEC])))) *g_opt[i].want = 1;     // stays
    }
    for (int i = 0; i < XO_N; i++) if (g_xWant[i]) g_xAny = 1;
    g_noteCb = g_obWant || g_lampWant || g_xAny;
    toggleText();
    if (!first) {
        int new_ = memcmp(v, &g_values, sizeof *v) != 0 || other, later = memcmp(&s->s, &g_startValues, sizeof s->s) != 0;
        if (g_vvWant && !vv) vvSetup();
        optionsDone();
        if (new_ || later) { g_said = later ? "CONFIG RELOADED + RESTART NEEDED" : "CONFIG RELOADED"; g_saidUntil = now() + 2; }
        if (s->say) logf_("%s", s->say);
        logf_("Settings file read again: %s%s", new_ ? "changes in use" : "nothing new", later ? "; shaders or addresses changed: only after a restart" : "");
    }
    g_values = *v;
}
// Every time the game has drawn to its window: new settings, and a message about them.
static void settingsFrame(void) {
    if (!g_newSettings) return;
    Settings *s = InterlockedExchangePointer((void *volatile *)&g_newSettings, NULL);
    if (s) settingsUse(s, 0);
    free(s);
}
static int settingsLabel(void) {                 // 1: shown
    static const FLOAT white[4] = { 1, 1, 1, 1 };
    if (!g_said) return 0;
    if (now() > g_saidUntil) { g_said = NULL; return 0; }
    label(g_said, white);
    return 1;
}
static void settingsSeen(const Settings *s) { memcpy(g_lastAt, s->at, sizeof g_lastAt); snprintf(g_lastOutside, sizeof g_lastOutside, "%s", s->outside); g_lastUsed = *s->outside && !strcmp(s->file, s->outside); }
static int settingsStamps(Stamp *a) { memset(a, 0, 2 * sizeof *a); a[0] = stampOf(g_own); a[1] = stampOf(g_lastOutside); return memcmp(a, g_lastAt, 2 * sizeof *a) != 0; }
static DWORD WINAPI settingsWatch(LPVOID unused) {
    (void)unused;
    int told = 0;
    while (g_reloadSecs > 0) {
        Stamp a[2], b[2];
        Sleep((DWORD)g_reloadSecs * 1000);
        if (!settingsStamps(a)) continue;
        Sleep(300);                              // an editor may still be writing
        settingsStamps(b);
        if (memcmp(a, b, sizeof a) || beingWritten(g_own) || (*g_lastOutside && beingWritten(g_lastOutside))) continue;
        Settings *s = calloc(1, sizeof *s);
        if (!s) continue;
        settingsRead(s);
        int gone = g_lastUsed && !strcmp(s->outside, g_lastOutside) && strcmp(s->file, s->outside);     // the file outside was in use and can't be read now
        Stamp own = stampOf(g_own), out = stampOf(s->outside);
        if (gone || !hasSettings(s->file) || beingWritten(s->file) || memcmp(&own, &s->at[0], sizeof own) || memcmp(&out, &s->at[1], sizeof out)) {      // empty, missing or being written: what was set stays, and it is tried again
            if (!told++) logf_("Settings file can't be read now, nothing changed");
            free(s);
            continue;
        }
        told = 0;
        settingsSeen(s);
        free(InterlockedExchangePointer((void *volatile *)&g_newSettings, s));
    }
    return 0;
}

static void setup(void) {
    static LONG once;
    if (InterlockedExchange(&once, 1)) return;
    char buf[MAX_PATH + 60];
    GetModuleFileNameA(g_self, g_dir, MAX_PATH - 12);
    char *slash = strrchr(g_dir, '\\');
    if (!slash) return;
    strcpy(slash, "\\perf_addon");
    snprintf(g_own, sizeof g_own, "%s\\perf_addon.ini", g_dir);
    snprintf(g_shaderDir, sizeof g_shaderDir, "%s\\shaders", g_dir);
    snprintf(buf, sizeof buf, "%s\\material_shaders\\spec.txt", g_dir);
    g_specThere = GetFileAttributesA(buf) != INVALID_FILE_ATTRIBUTES;

    Settings *s = calloc(1, sizeof *s);
    if (!s) return;
    settingsRead(s);
    settingsSeen(s);
    g_startValues = s->s;
    g_light = s->s.light; g_bxVs = s->s.bxVs;
    g_restCount = s->s.restCount; memcpy(g_restPs, s->s.restPs, sizeof g_restPs);
    mgSetup(s->s.mgPs, s->s.mgCount);
    g_live = s->v.reloadSecs > 0;
    g_enBuild = s->s.en[0]; g_enCode = s->s.en[1];
    int vars = enFind((uint8_t *)GetModuleHandleA(NULL));
    if (vars) g_enThread = mainThread();
    settingsUse(s, 1);

    gemFind((uint8_t *)GetModuleHandleA(NULL), s->s.gem[0], s->s.gem[1]);
    debugLoad();
    if (s->say) logf_("%s", s->say);
    if (*g_gemSays) logf_("Gem threads: %s", g_gemSays);
    gemSettle();
    free(s);
    logf_("Engine settings: %d of %d variables found%s%s", vars, EN_N, *g_enSays ? "; " : "", g_enSays);
    enWish();                                    // usually on the main thread already, before the engine draws anything
    enLook();
    if (g_live) logf_("Settings file: looked at every %d s", g_reloadSecs); else logf_("Settings file: read only once");
    logf_("Freeze protection: monitor %d, %d jobs per portion, stuck after %d ms, auto block %d, %d shaders blocked; Flush after each marker: %s", g_monitor, g_every, g_stallMs, g_guard, (int)g_skipCount, g_noFlush ? "left out" : "kept");
    for (int i = 0; i < g_capSizes; i++) logf_("Images of %dx%d: redrawn every %d frames", g_capSize[i], g_capSize[i], g_capEvery);
    logf_("Picture effects: %d listed, %s", g_fxCount, g_fxOn ? "on" : "off");
    logf_("Fast light: %s", !g_light ? "no shader given" : g_lightOn ? "on" : "off");
    if (!g_specThere) logf_("Short shaders: off, there is no folder material_shaders");
    for (int i = 0; i < g_skipCount; i++) logf_("Will skip shader %016llx", (unsigned long long)g_skip[i]);
    if (g_live) { HANDLE h = CreateThread(NULL, 0, settingsWatch, NULL, 0, NULL); if (h) CloseHandle(h); }
}
