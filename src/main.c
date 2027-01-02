// Performance add-on for Abyssal Lapidary (Unreal Engine 5, Direct3D 11): a d3d11.dll next to the game's program that passes everything on to the Windows one and
// does part of the work a cheaper way. Settings: perf_addon\perf_addon.ini, shaders: perf_addon\shaders. Nothing of the game is changed on disk.
// If perf_addon\debug.dll exists it is loaded too; it can log, measure and record (debug_api.h). Without it there is no log.
#define COBJMACROS
#define CINTERFACE
#define INITGUID
#include "debug_api.h"
#include <dxgi1_2.h>
#include <tlhelp32.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <emmintrin.h>

DEFINE_GUID(GUID_ShaderHash, 0x6b1f0a52, 0x3c1d, 0x4a77, 0x9e, 0x11, 0x52, 0xd0, 0x8a, 0x3e, 0x77, 0x41);

// ---------- forwarding to the real DLL ----------
extern const char *g_exportNames[];
extern const int g_exportCount;
extern void *g_real[];
static HMODULE g_self, g_realDll;

// ---------- time, log ----------
static DbgHooks D;                               // all NULL without debug.dll
static LARGE_INTEGER g_freq, g_start;
static LONG64 qpc(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static LONG64 tick(void) { return D.job ? qpc() : 0; }     // times that only the debug DLL shows
static double now(void) { return (double)(qpc() - g_start.QuadPart) / (double)g_freq.QuadPart; }
static void logf_(const char *fmt, ...) {
    if (!D.log) return;
    va_list a;
    va_start(a, fmt);
    D.log(fmt, a);
    va_end(a);
}

// ---------- settings ----------
static char g_dir[MAX_PATH], g_shaderDir[MAX_PATH + 16], g_ini[MAX_PATH + 32];
#define INI "perf_addon"

static int g_every = 200, g_stallMs = 1500, g_monitor = 1, g_guard = 1, g_fineTransparent;     // freeze protection, see sendMarker
static u64 g_skip[64];                           // shaders that are never used
static volatile LONG g_skipCount;
static int g_look, g_seeAll, g_recording, g_keep256;       // set by the debug DLL (debug_api.h)
static struct { u64 hash; int saved; } g_caught[64]; static volatile LONG g_caughts;     // shaders the safety catch has turned off since the start; saved: also in the file
static int g_live, g_reloadSecs, g_specThere;    // the settings file is looked at again while the game runs (settings.h); the folder material_shaders is there
static int g_toggles, g_toggleOn = 1, g_toggleSecs; static u64 g_toggleSteps; static char g_toggleText[64];    // toggles: how many have a 2 (toggle.h)
static int g_capEvery = 1, g_capSize[CAPS], g_capSizes, g_capSeen[CAPS], g_capSkip[CAPS], g_capAny;   // pictures that are redrawn only every Nth frame
static u64 g_capFrames[CAPS], g_capDraws[CAPS];
static u64 g_fx[16], g_light;                    // effects that can be left out (fx.h); the shader for point and spot lights
static int g_fxCount, g_fxOn = 1;
static int g_lightOn, g_lampWant, g_lampOn, g_lightFix = 1;    // fast light, also for lamps, also with special surfaces in view (batch.h)
static u64 g_lightSeen, g_batches, g_batched, g_single, g_lampFast, g_lampQuick, g_lampOwn;    // lamps drawn with the others, by themselves with the quick shader, by the game
static int g_gemOn; static u64 g_stoneQuick, g_stoneNew, g_stoneOwn;                            // cut stones (stone.h)
static int g_xWant[XO_N], g_xOn[XO_N], g_xAny;
static u64 g_xClears, g_xPassed, g_xCopied, g_idGhost, g_idPlain, g_idSun, g_idSky, g_idGlass, g_spDraws, g_spShort;
static int g_ghostPs, g_spec;                    // the pixel shader that is set: is it in the table of idle.h, and its first variant in spec.h (+1)
static int spKnown(u64 h);
static void spNew(void);
static int idGhost(u64 h);
static int g_fixReset, g_coreWant, g_coreUse;    // cores.h; Use: right now; fixReset: the fast light starts afresh
static int g_gemMore, g_gemCount = 4, g_gemHeld;  // threads that compute gems (gems.h); held: the debug DLL decides
static u64 g_bxVs; static int g_bxWant, g_bxEvery, g_bxUse, g_bxOn, g_bxWait;     // tests for hidden objects in groups (boxes.h)
static int g_mgWant, g_mgOn, g_mgMin, g_mgPs, g_mgNow;    // equal small models in one draw (merge.h); g_mgPs: the pixel shader that is set is one of them; g_mgNow: such a draw is being sent
static int g_noteCb;                             // the contents of settings buffers are needed by one of the options (notes.h)
static int g_vvWant, g_vvOn;                     // the driver's question for the Windows version answered from memory (version.h)
static int g_rbWant, g_rbOn;                     // buffers that shaders read once are used again (readpool.h)
static int g_noFlush;                            // cpu_no_extra_flush=1: no Flush after the signal of a freeze marker
#define RESTMAX 8
#define DUSTMAX 24
static int g_pbInPlace, g_rfSpecial, g_dustOn, g_restOn;        // rest.h
static int g_fuOn, g_pbOn, g_rfOn, g_skinWant, g_skinOn, g_obWant, g_obOn;        // Want: in use at all, On: right now
static u64 g_rfFast, g_rfOwn;
static u64 g_occTests;                           // the game's tests for hidden objects
enum { EN_MODELS, EN_NIS, EN_AA, EN_BLOOM, EN_CLOUDS, EN_CONTACT, EN_DFAO, EN_REFLECTION, EN_BLUR, EN_TIMING, EN_HIDDEN, EN_N };
static int g_enOn[EN_N], g_enScale; // settings of the engine (engine.h): on right now; the number that belongs to EN_MODELS
static int g_enBusy;                             // the engine uses effects that need the picture of movements or the depth pyramid
static u32 g_enBuild, g_enCode;                  // where the engine's functions were last seen

// All options with 0 off, 1 on, 2 switching between the two. otherwise: when the file doesn't have it. now: the variable that says whether it is on, with these values for on and off.
// want: set when the option needs to follow what the game does; late: that can also begin in the middle of the game. used: not 0 in the settings, and possible.
#define XO(key, i) { key, 0, &g_xOn[i], &g_xWant[i], 0, 1, 0, 0, 0 }
#define EN(key, i) { key, 0, &g_enOn[i], NULL, 0, 1, 0, 0, 0 }
static struct { const char *key; int otherwise, *now, *want, late, on, off, used, toggles; } g_opt[] = {
    { "cpu_no_extra_flush", 0, &g_noFlush, NULL, 0, 1, 0, 0, 0 },
    { "visual_second_view_less_often", 1, &g_capEvery, NULL, 0, 1, 1, 0, 0 },      // on: every Nth frame
    { "visual_hide_smoke", 0, &g_fxOn, NULL, 0, 0, 1, 0, 0 },
    { "visual_hide_dust", 0, &g_dustOn, NULL, 0, 1, 0, 0, 0 },
    { "shader_quick_outline", 0, &g_restOn, NULL, 0, 1, 0, 0, 0 },
    XO("data_quick_clear", XO_CLEAR), XO("pass_skip_copies", XO_STRAIGHT), XO("hidden_skip_invisible_draws", XO_GHOST), XO("shader_plain_stone_depth", XO_PLAIN), XO("pass_skip_motion_picture", XO_MOTION),
    XO("light_sun_only_when_visible", XO_SUN), XO("light_sky_only_when_visible", XO_SKY), XO("light_glass_only_when_visible", XO_GLASS), XO("pass_skip_depth_pyramid", XO_PYRAMID), XO("shader_short_materials", XO_SPEC),
    { "hidden_fewer_tests", 1, &g_bxOn, &g_bxUse, 0, 1, 0, 0, 0 },
    { "light_all_in_one_pass", 1, &g_lightOn, NULL, 0, 1, 0, 0, 0 },
    { "light_rect_lamps_in_one_pass", 0, &g_lampOn, &g_lampWant, 0, 1, 0, 0, 0 },
    { "light_special_surfaces_in_one_pass", 1, &g_lightFix, NULL, 0, 1, 0, 0, 0 }, // special surfaces: only those pixels the game's own way
    { "light_quick_reflections", 0, &g_rfOn, NULL, 0, 1, 0, 0, 0 },
    { "shader_quick_cut_gems", 0, &g_gemOn, NULL, 0, 1, 0, 0, 0 },
    { "model_quick_animation", 0, &g_skinOn, &g_skinWant, 0, 1, 0, 0, 0 },
    { "model_place_once", 0, &g_obOn, &g_obWant, 0, 1, 0, 0, 0 },
    { "model_merge_equal_stones", 0, &g_mgOn, &g_mgWant, 0, 1, 0, 0, 0 },
    { "data_quick_upload", 0, &g_fuOn, NULL, 0, 1, 0, 0, 0 },
    { "cpu_reuse_settings_buffers", 0, &g_pbOn, NULL, 0, 1, 0, 0, 0 },
    { "cpu_reuse_particle_buffers", 0, &g_rbOn, &g_rbWant, 1, 1, 0, 0, 0 },
    { "cpu_remember_windows_version", 0, &g_vvOn, &g_vvWant, 1, 1, 0, 0, 0 },
    { "cpu_own_core_for_drawing", 0, &g_coreUse, &g_coreWant, 1, 1, 0, 0, 0 },
    { "cpu_more_gem_threads", 0, &g_gemMore, NULL, 0, 1, 0, 0, 0 },
    EN("engine_simpler_models", EN_MODELS), EN("engine_no_nis_upscaler", EN_NIS), EN("engine_no_antialiasing", EN_AA), EN("engine_no_bloom", EN_BLOOM), EN("engine_no_clouds", EN_CLOUDS),
    EN("engine_no_contact_shadows", EN_CONTACT), EN("engine_no_distance_field_shading", EN_DFAO), EN("engine_no_lumen_reflections", EN_REFLECTION), EN("engine_no_menu_blur", EN_BLUR), EN("engine_no_timing_log", EN_TIMING),
    EN("engine_skip_hidden_objects", EN_HIDDEN) };
#undef EN
#define OPTS ((int)(sizeof g_opt / sizeof *g_opt))
static int optionAt(const int *now_) { for (int i = 0; i < OPTS; i++) if (g_opt[i].now == now_) return i; return 0; }

// ---------- jobs ----------
static u64 g_seq, g_frame, g_frameSeq;           // jobs so far; frames with a 3D scene; the first job of this one
static u64 g_depthClears, g_skipped;
static volatile LONG64 g_marker;                 // last marker sent to the chip
static u64 g_markers;
static int g_pending;                            // work since then
static u64 g_vs, g_ps, g_gs, g_cs;
static int g_skVS, g_skPS, g_skCS;
static u32 g_rtw, g_rth, g_rtfmt, g_nrt, g_hasDs;
static int g_drawBase; static UINT g_drawFirstInst;
static ID3D11DeviceContext *g_ctx;
static ID3D11DeviceContext4 *g_ctx4;
static ID3D11Fence *g_fence;
static ID3D11Device3 *g_dev;                     // kept alive by g_ctx4
static ID3D11Device3Vtbl OD;                     // original device functions
// Work of the add-on that stands for jobs of the game: counted like those, and reported.
static void ownJob(const OwnJob *j) { if (D.own) D.own(j); g_seq++; }
static void ownEnd(void) { if (D.ownEnd) D.ownEnd(); }
static CRITICAL_SECTION g_stateLock;

// ---------- start ----------
static void settle(void);
static void debugLoad(void);
static void toggleText(void);
static void settingsFrame(void);
static int settingsLabel(void);
static const char *g_said; static double g_saidUntil;   // a message about the settings file, and how long it stays
static void poolPlace(void);
// ---------- the stand-in for the device context ----------
// The game gets this stand-in for the device context. Unhooked functions go through small assembly
// thunks (stubs.S) that swap in the real object, so Windows cannot overwrite the hooks.
typedef struct { void **vt; ID3D11DeviceContext *real; } Wrap;
extern void *g_thunks[SLOTS];
static void *g_wrapVt[SLOTS];
static Wrap g_wraps[64];
static volatile LONG g_wrapCount;
#define RC(c) (((Wrap *)(c))->real)
#define RV(c) (RC(c)->lpVtbl)

static int mine(void *c) { return c && (RC(c) == g_ctx || (void *)RC(c) == (void *)g_ctx4); }

static void *wrap(void *real) {
    if (!real) return NULL;
    LONG n = g_wrapCount;
    for (LONG i = 0; i < n; i++)
        if (&g_wraps[i] == real || (void *)g_wraps[i].real == real) return &g_wraps[i];
    if (n >= 64) return real;
    g_wraps[n].vt = g_wrapVt;
    g_wraps[n].real = real;
    MemoryBarrier();
    g_wrapCount = n + 1;
    return &g_wraps[n];
}

static int capIndex(u32 w, u32 h, u32 fmt) {      // not shadow maps, which can have the same size: they are depth without stencil, a view's depth has stencil
    if (fmt == DXGI_FORMAT_R16_TYPELESS || fmt == DXGI_FORMAT_D16_UNORM || fmt == DXGI_FORMAT_R32_TYPELESS || fmt == DXGI_FORMAT_D32_FLOAT) return -1;
    for (int i = 0; i < g_capSizes; i++) if (w == h && w == (u32)g_capSize[i]) return g_keep256 && w == 256 ? -1 : i;
    return -1;
}

static int inSkip(u64 h) {
    for (int i = 0; i < g_skipCount; i++)
        if (h && g_skip[i] == h) return 1;
    return 0;
}

#include "patch.h"
#include "rest.h"
#include "notes.h"
// What is special about a lamp's settings, so that batch.h knows before drawing.
enum { LAMP_KNOWN = 1, LAMP_STATIC = 2, LAMP_CONTACT = 4, LAMP_DOORS = 8, LAMP_FALLOFF = 16 };
typedef struct { u32 kind; float mask[4], contact, angle, length, falloff; } LampNote;
static LampNote lampNote(ID3D11Buffer *b) {
    Note *k = noteFind(b);
    if (!k || k->valid < 160) return (LampNote){ 0 };
    const float *f = k->data;
    u32 bits;
    memcpy(&bits, f + 10, 4);
    LampNote n = { LAMP_KNOWN, { f[0], f[1], f[2], f[3] }, f[6], f[36], f[37], f[19] };
    if (f[0] != 0 || f[1] != 0 || f[2] != 0 || f[3] != 0) n.kind |= LAMP_STATIC;
    if (bits > 1 && f[6] != 0) n.kind |= LAMP_CONTACT;
    if (f[36] > 0.035f) n.kind |= LAMP_DOORS;
    if (f[19] != 0) n.kind |= LAMP_FALLOFF;
    return n;
}
static void noteBuffer(ID3D11Buffer *b, const void *data) { Note *n = g_noteCb ? noteRes((ID3D11Resource *)b) : NULL; if (NOTE_CB(n)) noteFull(n, data); }   // a new one, or one from the pool
#include "version.h"
#include "pool.h"
static struct { ID3D11Buffer *b; UINT first; } g_psCb[14];   // settings the game has set for pixel shaders; kept alive by being set
#include "cores.h"
static void gemSettle(void);
static void enWish(void);
#include "engine.h"
#include "gems.h"
#include "uploads.h"
static int isBackBuffer(ID3D11Resource *r) {
    IDXGIResource *x = NULL;
    DXGI_USAGE u = 0;
    if (FAILED(ID3D11Resource_QueryInterface(r, &IID_IDXGIResource, (void **)&x))) return 0;
    if (FAILED(IDXGIResource_GetUsage(x, &u))) u = 0;
    IDXGIResource_Release(x);
    return (u & DXGI_USAGE_BACK_BUFFER) != 0;
}
static int xAlias(ID3D11ShaderResourceView *v);
static void xCopy(ID3D11Resource *d, ID3D11Resource *s);
#include "recipes.h"
#include "fx.h"
#include "batch.h"
#include "reflect.h"
#include "skin.h"
#include "objects.h"
#include "stone.h"
#include "extra.h"
#include "idle.h"
#include "spec.h"
#include "toggle.h"

// ---------- freeze protection ----------
// Certain draws can keep the chip busy for seconds; after 10 Windows resets the driver and the game crashes. Markers send the work to the chip in portions and
// show how far it has got. Draws whose size the chip decides itself ("indirect") get a marker of their own: when the chip is stuck in one, its shader is turned off.
static struct { volatile LONG64 marker; u64 hash; } g_alone[64];     // markers with nothing but one indirect draw
static u64 g_markSeq;                            // jobs as of the last marker
static void sendMarker(void) {
    LONG64 t = tick();
    g_pending = 0;
    ID3D11DeviceContext4_Signal(g_ctx4, g_fence, (u64)InterlockedIncrement64(&g_marker));
    // cpu_no_extra_flush=1: Signal sends everything off by itself. Only tested on an Intel HD 4400.
    if (!g_noFlush) ID3D11DeviceContext4_Flush(g_ctx4);
    g_markers++;
    g_markSeq = g_seq;
    if (D.marker) D.marker(t);
}
#define INDIRECT(type) ((type) == DRAWIDXIND || (type) == DRAWIND)
// Transparent effects are drawn to 16-bit float targets; with freeze_monitor_transparent=1 they get a marker each, too.
#define FINE(type) (INDIRECT(type) || (g_fineTransparent && (type) <= DRAWIND && g_rtfmt == DXGI_FORMAT_R16G16B16A16_FLOAT))
static void noteAlone(void) {                    // before an indirect draw is sent; the watchdog thread reads it
    LONG64 m = g_marker + 1;
    if (g_seq != g_markSeq) return;              // something else is in this portion: it could be that
    g_alone[m & 63].marker = 0; MemoryBarrier();
    g_alone[m & 63].hash = g_ps ? g_ps : g_vs; MemoryBarrier();
    g_alone[m & 63].marker = m; MemoryBarrier();
}
// The chip is stuck behind marker `done`. If that is a single indirect draw, its shader isn't used from now on, also next time. On the watchdog thread; pre() reads the list.
static void guard(u64 done) {
    LONG64 m = (LONG64)done + 1;
    LONG c = g_skipCount;
    if (!g_guard || g_alone[m & 63].marker != m) return;
    u64 h = g_alone[m & 63].hash;
    if (!h || inSkip(h) || c >= 64) return;
    g_skip[c] = h;
    MemoryBarrier();
    g_skipCount = c + 1;
    char list[1024], add[32];
    GetPrivateProfileStringA(INI, "freeze_auto_block_shaders", "", list, sizeof list - 32, g_ini);
    snprintf(add, sizeof add, "%s%016llx", *list ? ", " : "", (unsigned long long)h);
    strcat(list, add);
    BOOL ok = WritePrivateProfileStringA(INI, "freeze_auto_block_shaders", list, g_ini);
    HANDLE file = CreateFileA(g_ini, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (file != INVALID_HANDLE_VALUE) { FlushFileBuffers(file); CloseHandle(file); }     // onto the disk now: the whole PC may have to be reset
    LONG k = g_caughts;
    if (k < 64) { g_caught[k].hash = h; g_caught[k].saved = ok; MemoryBarrier(); g_caughts = k + 1; }
    logf_("SAFETY CATCH: turned off shader %016llx (saved for next time: %s)", (unsigned long long)h, ok ? "yes" : "no");
}

// ---------- before and after each job of the game ----------
// Returns 1 when it must be left out.
static int pre(void *c, u32 type, u32 a, u32 b, u32 cc) {
    if (!mine(c)) return 0;
    if (g_pbPending) poolApply();
    int compute = type == DISPATCH || type == DISPATCHIND, draw = type <= DRAWIND;
    if (draw && g_obWant && OB.kind < 0) objOff();  // before anything below draws with the shader that is set
    int lamp = draw && g_lightOn && g_light && g_lampOn && g_ps == LAMP_PS, light = lamp || (draw && g_lightOn && g_light && g_ps == g_light);
    if (draw && g_light && g_ps == g_light) g_lightSeen++;
    if (B.n && !light && type != UPDATE && !(draw && !INDIRECT(type) && batchMayWait())) batchFlush();
    if (type == CLEARDSV) g_depthClears++;  // only 3D drawing clears a depth buffer, interface drawing does not
    int cap = draw && g_capEvery > 1 ? capIndex(g_rtw, g_rth, g_rtfmt) : -1;
    if (cap >= 0) {
        g_capSeen[cap] = 1;
        if (g_capSkip[cap]) { g_capDraws[cap]++; if (D.left) D.left(type, a, b, cc); return 1; }
    }
    if (draw && !g_fxOn && isFx(g_ps) && copyInstead()) { if (g_recording) D.dirty(g_rtRes); g_lastRt = g_rtRes; return 1; }
    int skip = (compute && g_skCS) || (draw && (g_skVS || g_skPS)) || (INDIRECT(type) && (inSkip(g_ps) || inSkip(g_vs)));
    if (INDIRECT(type) && D.indirect) D.indirect(skip);
    if (skip) {
        if (compute) g_restDone++;
        g_skipped++;
        return 1;
    }
    if (draw && g_nrt) g_lastRt = g_rtRes;
    if (g_xOn[XO_STRAIGHT] && xJob(type, a)) { g_skipped++; return 1; }
    if (g_xAny && idJob(type)) { if (g_xSet) { xBack(); g_xSet = 0; } g_skipped++; return 1; }
    if (g_look) D.look(type, a, b, cc);
    if (light) {
        int r = batchAdd(lamp);
        if (r == 1) return 1;
        if (r == 2) maskOn();  // drawn now too, but only on the special surfaces
        if (!r && lamp) lampAlone();
    }
    if (draw && g_rfOn && g_ps == REFLECT_PS) {
        int r = reflectDraw();
        if (r == 1) return 1;
        if (r == 2) maskOnWith(RF.own);
    }
    if (g_obWant) { if (draw) { if (objDraw(type, a, b, cc)) { g_skipped++; return 1; } } else if (compute || type == CLEARUAVU || type == CLEARUAVF) OB.dirty = 1; }
    if (compute && g_skinWant) {
        int k = type == DISPATCH ? skinKind(g_cs) : -1;
        if (k < 0) skinOther(); else if (skinSee(k, a, b, cc)) return 1;
    }
    if (g_gemOn && draw && g_ps == GEM_PS && !INDIRECT(type)) stoneOn();
    if (g_xAny && draw) { if (g_spec) { if (g_xOn[XO_SPEC] && !INDIRECT(type)) spDraw(); else spOff(); } idDraw(); }
    if (g_monitor && g_fence && g_pending && FINE(type)) sendMarker();
    if (D.job) D.job(type, a, b, cc);
    if (INDIRECT(type)) noteAlone();
    g_seq++;
    return 0;
}
static void post(void *c, u32 type) {
    if (!mine(c)) return;
    if (D.called) D.called();
    if (g_maskOn) maskOff();
    if (g_lampGame) lampOff();
    if (ST.game) stoneOff();
    if (g_xSet) { xBack(); g_xSet = 0; }
    if (g_skinSet) skinOff();
    g_obSet = 0;
    if (!g_fence) return;
    if (D.jobEnd) D.jobEnd(type);
    if (!g_monitor) return;
    g_pending++;
    if (g_pending >= g_every || (g_every <= 16 && (type == DISPATCH || type == DISPATCHIND)) || FINE(type)) sendMarker();
}
// The game stopped drawing to its window, and there was a 3D scene. (Hooking Present instead isn't possible: the Steam overlay hooks it too, and the two then call each other forever.)
static void frameEnd(void) {
    static int count[CAPS];
    static double last;
    g_frame++;
    g_frameSeq = g_seq;
    g_depthClears = 0;
    // Second views: drawn when they are new, then only every Nth frame.
    g_capAny = 0;
    for (int i = 0; i < g_capSizes; i++) {
        if (g_capSeen[i]) { g_capFrames[i]++; count[i]++; g_capSkip[i] = g_capEvery > 1 && count[i] % g_capEvery != 0; }
        else { count[i] = 0; g_capSkip[i] = 0; }
        g_capAny |= g_capSkip[i];
        g_capSeen[i] = 0;
    }
    if (now() - last >= 5) { last = now(); settle(); }
    enLook();
    if (g_toggles) toggleStep();
    if (D.frame) D.frame();
}

// ---------- hooks: jobs ----------
typedef ID3D11DeviceContext Ctx;
static u32 g_mgEnd[SLOTS]; static void mgFlush(void); static int mgWaits(void);
#define MG_WAITS mgWaits()
static int mgStart(Ctx *c, UINT n, UINT s, INT b);
static void mgShader(u64 h, const void *code, SIZE_T len);
static int mgKnownPs(u64 h);
#include "boxes.h"
// Writes to settings buffers don't count as jobs, but still for the markers (g_pending): these send the work off in portions, and larger portions may freeze the chip.
// The game writes to a buffer or picture with UpdateSubresource. Returns 1 when nothing has to be done: the settings buffer already holds just that.
static int seeWrite(ID3D11Resource *d, const D3D11_BOX *b, const void *p, int *cb) {
    Note *n = d && p ? noteRes(d) : NULL;
    *cb = 0;
    if (NOTE_CB(n) && g_noteCb) {                // no picture, no list of copies, and nothing a waiting model reads
        int same = noteWrite(n, b, p);
        g_ntWrites++;
        if (g_skCbs) skinUpdate(d, b, p);
        *cb = 1;
        if (same && n->usage == D3D11_USAGE_DEFAULT) { g_ntSame++; return 1; }
        if (g_obWant) objTouch(d);
        if (B.n) batchTouch(d);
        return 0;
    }
    if (g_bxUse && n && n->kind == NOTE_BUFFER && (n->bind & D3D11_BIND_VERTEX_BUFFER) && n->size == BX.size) boxWrote(d, b, p);
    if (ST.n) stoneWrote(d);
    if (g_obWant && d && p) objUpdate(d, b, p);
    if (g_skCbs && d && p) skinUpdate(d, b, p);
    if (SK.waiting) skinTouch(d);
    if (B.n) batchTouch(d);
    return 0;
}
static void spoil(ID3D11Resource *d) { if (BX.nBuf) boxSpoil(d); Note *n = d ? noteFind(d) : NULL; if (n && n->kind == NOTE_BUFFER) noteFull(n, NULL); }   // changed in a way that isn't followed
static int enter(void *c) { return D.enter && mine(c) ? D.enter() : 0; }
#define LEAVE(in) do { if (in) D.leave(); } while (0)
#define JOB(c, ty, a, b, cc, call) do { int in_ = enter(c); if (pre(c, ty, (u32)(a), (u32)(b), (u32)(cc))) { LEAVE(in_); return; } call; post(c, ty); LEAVE(in_); } while (0)

static void STDMETHODCALLTYPE hDrawIndexed(Ctx *c, UINT n, UINT s, INT b) { if (g_mgPs && g_mgOn && mine(c) && mgStart(c, n, s, b)) return; g_drawBase = b; g_drawFirstInst = 0; JOB(c, DRAWIDX, n, s, b, if (g_obSet && mine(c)) RV(c)->DrawIndexedInstanced(RC(c), n, 1, s, b, g_obAt); else RV(c)->DrawIndexed(RC(c), n, s, b)); }
static void STDMETHODCALLTYPE hDraw(Ctx *c, UINT n, UINT s) { g_drawBase = 0; g_drawFirstInst = 0; JOB(c, DRAW, n, s, 0, RV(c)->Draw(RC(c), n, s)); }
static void STDMETHODCALLTYPE hDrawIndexedInstanced(Ctx *c, UINT n, UINT i, UINT s, INT b, UINT si) { g_drawBase = b; g_drawFirstInst = si; JOB(c, DRAWIDXINST, n, i, s, RV(c)->DrawIndexedInstanced(RC(c), n, i, s, b, g_obSet && mine(c) ? g_obAt : si)); }
static void STDMETHODCALLTYPE hDrawInstanced(Ctx *c, UINT n, UINT i, UINT s, UINT si) { g_drawBase = 0; g_drawFirstInst = si; JOB(c, DRAWINST, n, i, s, RV(c)->DrawInstanced(RC(c), n, i, s, si)); }
static void STDMETHODCALLTYPE hDrawAuto(Ctx *c) { JOB(c, DRAWAUTO, 0, 0, 0, RV(c)->DrawAuto(RC(c))); }
static void STDMETHODCALLTYPE hDrawIndexedInstancedIndirect(Ctx *c, ID3D11Buffer *b, UINT o) { if (g_recording) D.args(b); JOB(c, DRAWIDXIND, o, 0, 0, RV(c)->DrawIndexedInstancedIndirect(RC(c), b, o)); }
static void STDMETHODCALLTYPE hDrawInstancedIndirect(Ctx *c, ID3D11Buffer *b, UINT o) { if (g_recording) D.args(b); JOB(c, DRAWIND, o, 0, 0, RV(c)->DrawInstancedIndirect(RC(c), b, o)); }
// Models that wait to be bent: something reads or changes their buffers.
#define SKTOUCH(c, r) if (SK.waiting && mine(c)) skinTouch(r);
#define FLD(c, r) if (g_recording && mine(c)) D.dirty((ID3D11Resource *)(r));   // contents change without a recorded job
#define SKCOPY(c, d, s) FLD(c, d) if (D.copied && mine(c)) D.copied(d, s); if (mine(c)) spoil(d); if (XT.nAlias && mine(c)) xCopy(d, s); STONEWROTE(c, d) if (g_skLive && mine(c)) { skinUse(s); skinCopyTo(d); skinTouch(d); } if (g_obWant && mine(c)) objSpoil(d);
static void STDMETHODCALLTYPE hIASetVB(Ctx *c, UINT s, UINT n, ID3D11Buffer *const *b, const UINT *st, const UINT *o) { if (g_skLive && mine(c)) for (UINT i = 0; b && i < n; i++) if (b[i]) skinUseVB(b[i]); if (g_obWant && mine(c)) objVB(s, n, b, st, o); RV(c)->IASetVertexBuffers(RC(c), s, n, b, st, o); }
static void STDMETHODCALLTYPE hVSSetSRV(Ctx *c, UINT s, UINT n, ID3D11ShaderResourceView *const *v) { if (g_skLive && mine(c)) for (UINT i = 0; v && i < n; i++) skinUseVS((ID3D11View *)v[i]); if (g_obWant && s < 3 && mine(c)) objSRV(s, n, v); RV(c)->VSSetShaderResources(RC(c), s, n, v); }
static void STDMETHODCALLTYPE hCSSetSRV(Ctx *c, UINT s, UINT n, ID3D11ShaderResourceView *const *v) { if (g_skLive && mine(c)) for (UINT i = 0; v && i < n; i++) skinUseCS((ID3D11View *)v[i]); RV(c)->CSSetShaderResources(RC(c), s, n, v); }
static void STDMETHODCALLTYPE hIASetIL(Ctx *c, ID3D11InputLayout *l) { if (g_obWant && mine(c)) objIL(l); RV(c)->IASetInputLayout(RC(c), l); }
static void STDMETHODCALLTYPE hVSSetCB(Ctx *c, UINT s, UINT n, ID3D11Buffer *const *b) { if (g_obWant && s < 2 && mine(c)) objCB(s, n, b, NULL, NULL); RV(c)->VSSetConstantBuffers(RC(c), s, n, b); }
static void STDMETHODCALLTYPE hVSSetCB1(Ctx *c, UINT s, UINT n, ID3D11Buffer *const *b, const UINT *f, const UINT *m) { if (g_obWant && s < 2 && mine(c)) objCB(s, n, b, f, m); ID3D11DeviceContext1 *r = (ID3D11DeviceContext1 *)RC(c); r->lpVtbl->VSSetConstantBuffers1(r, s, n, b, f, m); }
static void STDMETHODCALLTYPE hPSSetCB(Ctx *c, UINT s, UINT n, ID3D11Buffer *const *b) { if (mine(c)) for (UINT i = 0; b && i < n && s + i < 14; i++) { g_psCb[s + i].b = b[i]; g_psCb[s + i].first = 0; } RV(c)->PSSetConstantBuffers(RC(c), s, n, b); }
static void STDMETHODCALLTYPE hPSSetCB1(Ctx *c, UINT s, UINT n, ID3D11Buffer *const *b, const UINT *f, const UINT *m) { if (mine(c)) for (UINT i = 0; b && i < n && s + i < 14; i++) { g_psCb[s + i].b = b[i]; g_psCb[s + i].first = f ? f[i] : 0; } ID3D11DeviceContext1 *r = (ID3D11DeviceContext1 *)RC(c); r->lpVtbl->PSSetConstantBuffers1(r, s, n, b, f, m); }
static void STDMETHODCALLTYPE hDiscard(Ctx *c, ID3D11Resource *r) { if (mine(c)) spoil(r); ID3D11DeviceContext1 *x = (ID3D11DeviceContext1 *)RC(c); x->lpVtbl->DiscardResource(x, r); }
static void STDMETHODCALLTYPE hUnmap(Ctx *c, ID3D11Resource *r, UINT s) { FLD(c, r) if (g_skLive && r && mine(c) && skinUnmap(r)) return; if (g_noteCb && r && mine(c)) noteUnmapped(r); RV(c)->Unmap(RC(c), r, s); }
static void STDMETHODCALLTYPE hDispatch(Ctx *c, UINT x, UINT y, UINT z) { JOB(c, DISPATCH, x, y, z, RV(c)->Dispatch(RC(c), x, y, z)); }
static void STDMETHODCALLTYPE hDispatchIndirect(Ctx *c, ID3D11Buffer *b, UINT o) { if (g_recording) D.args(b); JOB(c, DISPATCHIND, o, 0, 0, RV(c)->DispatchIndirect(RC(c), b, o)); }
static void STDMETHODCALLTYPE hCopySubresourceRegion(Ctx *c, ID3D11Resource *d, UINT ds, UINT x, UINT y, UINT z, ID3D11Resource *s, UINT ss, const D3D11_BOX *b) { SKCOPY(c, d, s) JOB(c, COPYREG, ds, ss, 0, RV(c)->CopySubresourceRegion(RC(c), d, ds, x, y, z, s, ss, b)); }
static void STDMETHODCALLTYPE hCopyResource(Ctx *c, ID3D11Resource *d, ID3D11Resource *s) { SKCOPY(c, d, s) JOB(c, COPYRES, 0, 0, 0, RV(c)->CopyResource(RC(c), d, s)); }
static void STDMETHODCALLTYPE hUpdateSubresource(Ctx *c, ID3D11Resource *d, UINT ds, const D3D11_BOX *b, const void *p, UINT rp, UINT dp) { FLD(c, d) int cb_ = 0; if (mine(c)) { if (seeWrite(d, b, p, &cb_)) { g_pending++; return; } if (cb_ && !g_seeAll) { int in_ = enter(c); RV(c)->UpdateSubresource(RC(c), d, ds, b, p, rp, dp); g_pending++; LEAVE(in_); return; } } if (D.upload && mine(c)) D.upload(d, ds, b, p, rp, dp); JOB(c, UPDATE, ds, b ? b->right - b->left : 0, rp, if (!g_fuOn || !mine(c) || !upFast(d, b, p)) RV(c)->UpdateSubresource(RC(c), d, ds, b, p, rp, dp)); }
static void STDMETHODCALLTYPE hCopyStructureCount(Ctx *c, ID3D11Buffer *d, UINT o, ID3D11UnorderedAccessView *v) { FLD(c, d) JOB(c, COPYCOUNT, o, 0, 0, RV(c)->CopyStructureCount(RC(c), d, o, v)); }
// In frames where the second view is not redrawn, its targets must not be cleared either.
static int keepCapture(Ctx *c, void *view) {
    if (!g_capAny || !view || !mine(c)) return 0;
    ID3D11Resource *r = NULL;
    D3D11_RESOURCE_DIMENSION dim;
    D3D11_TEXTURE2D_DESC t = { 0 };
    ID3D11View_GetResource((ID3D11View *)view, &r);
    if (!r) return 0;
    ID3D11Resource_GetType(r, &dim);
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) ID3D11Texture2D_GetDesc((ID3D11Texture2D *)r, &t);
    ID3D11Resource_Release(r);
    int i = capIndex(t.Width, t.Height, t.Format);
    return i >= 0 && g_capSkip[i];
}
static void STDMETHODCALLTYPE hClearRTV(Ctx *c, ID3D11RenderTargetView *v, const FLOAT f[4]) { if (keepCapture(c, v)) return; if (g_xOn[XO_STRAIGHT] && mine(c)) xCleared(v, f); if (g_xOn[XO_MOTION] && !g_enBusy && mine(c) && idClear(v, f)) return; if (g_recording) D.clear((ID3D11View *)v, f, 0, 0, 0); JOB(c, CLEARRTV, 0, 0, 0, RV(c)->ClearRenderTargetView(RC(c), v, f)); }
static void STDMETHODCALLTYPE hClearUAVU(Ctx *c, ID3D11UnorderedAccessView *v, const UINT f[4]) { if (g_recording) D.clear((ID3D11View *)v, f, 0, 0, 0); JOB(c, CLEARUAVU, 0, 0, 0, if (!g_xOn[XO_CLEAR] || !mine(c) || !xClear(v, f)) RV(c)->ClearUnorderedAccessViewUint(RC(c), v, f)); }
static void STDMETHODCALLTYPE hClearUAVF(Ctx *c, ID3D11UnorderedAccessView *v, const FLOAT f[4]) { if (g_recording) D.clear((ID3D11View *)v, f, 0, 0, 0); JOB(c, CLEARUAVF, 0, 0, 0, RV(c)->ClearUnorderedAccessViewFloat(RC(c), v, f)); }
static void STDMETHODCALLTYPE hClearDSV(Ctx *c, ID3D11DepthStencilView *v, UINT fl, FLOAT d, UINT8 s) { if (keepCapture(c, v)) return; if (g_recording) D.clear((ID3D11View *)v, NULL, fl, d, s); JOB(c, CLEARDSV, fl, 0, 0, RV(c)->ClearDepthStencilView(RC(c), v, fl, d, s)); }
static void STDMETHODCALLTYPE hGenerateMips(Ctx *c, ID3D11ShaderResourceView *v) { if (g_recording && mine(c)) D.dirtyView((ID3D11View *)v); JOB(c, GENMIPS, 0, 0, 0, RV(c)->GenerateMips(RC(c), v)); }
static void STDMETHODCALLTYPE hResolve(Ctx *c, ID3D11Resource *d, UINT ds, ID3D11Resource *s, UINT ss, DXGI_FORMAT f) { FLD(c, d) JOB(c, RESOLVE, ds, ss, f, RV(c)->ResolveSubresource(RC(c), d, ds, s, ss, f)); }
static HRESULT STDMETHODCALLTYPE hMap(Ctx *c, ID3D11Resource *r, UINT s, D3D11_MAP t, UINT f, D3D11_MAPPED_SUBRESOURCE *m) { int in_ = enter(c); STONEWROTE(c, r) if (g_skLive && r && mine(c) && skinMap(r, s, t, m)) { LEAVE(in_); return S_OK; } Note *k_ = r && mine(c) && g_noteCb ? noteRes(r) : NULL; if (!NOTE_CB(k_)) k_ = NULL; if (!k_) { SKTOUCH(c, r) } if (g_pbPending && mine(c)) poolApply(); if (B.n && mine(c)) batchTouch(r); LONG64 q = tick(); HRESULT h = RV(c)->Map(RC(c), r, s, t, f, m); if (D.mapped && mine(c)) D.mapped(r, t, q); if (k_ && m && SUCCEEDED(h)) { noteMapped(r, k_, t, m->pData); } if (g_obWant && r && m && SUCCEEDED(h) && mine(c)) objSpoil(r); LEAVE(in_); return h; }
static void STDMETHODCALLTYPE hUpdateSubresource1(Ctx *c, ID3D11Resource *d, UINT ds, const D3D11_BOX *b, const void *p, UINT rp, UINT dp, UINT f) { FLD(c, d) int cb_ = 0; if (mine(c)) { if (seeWrite(d, b, p, &cb_)) return; if (g_pbPending) poolApply(); } ID3D11DeviceContext1 *r = (ID3D11DeviceContext1 *)RC(c); if (D.upload && mine(c) && D.upload(d, ds, b, p, rp, dp)) { JOB(c, UPDATE, ds, 0, rp, if (!g_fuOn || f || !upFast(d, b, p)) r->lpVtbl->UpdateSubresource1(r, d, ds, b, p, rp, dp, f)); return; } if (cb_ || !g_fuOn || f || !mine(c) || !upFast(d, b, p)) r->lpVtbl->UpdateSubresource1(r, d, ds, b, p, rp, dp, f); }
static void STDMETHODCALLTYPE hCopySubresourceRegion1(Ctx *c, ID3D11Resource *d, UINT ds, UINT x, UINT y, UINT z, ID3D11Resource *s, UINT ss, const D3D11_BOX *b, UINT f) { SKCOPY(c, d, s) if (g_pbPending && mine(c)) poolApply(); if (B.n && mine(c)) batchFlush(); ID3D11DeviceContext1 *r = (ID3D11DeviceContext1 *)RC(c); r->lpVtbl->CopySubresourceRegion1(r, d, ds, x, y, z, s, ss, b, f); }
static HRESULT STDMETHODCALLTYPE hGetData(Ctx *c, ID3D11Asynchronous *a, void *p, UINT n, UINT f) {
    int in_ = enter(c);
    LONG64 q = tick();
    HRESULT h;
    Note *bx = g_bxUse && a && mine(c) ? noteFind(a) : NULL;
    if (bx && !(bx->kind == NOTE_QUERY && (bx->bxAsk || bx->bxGen))) bx = NULL;
    if (!bx || !boxAsk(c, bx, p, n, f, &h)) { h = RV(c)->GetData(RC(c), a, p, n, f); if (bx && h == S_OK && p && n >= 8) { u64 px; memcpy(&px, p, 8); boxAnswer(bx, px); } }
    LEAVE(in_);
    if (D.asked && mine(c)) D.asked(a, h, q);
    return h;
}
static void STDMETHODCALLTYPE hBegin(Ctx *c, ID3D11Asynchronous *a) {  // counts the game's tests for hidden objects
    Note *k = mine(c) && a ? noteFind(a) : NULL;
    if (k) { if (k->query == D3D11_QUERY_OCCLUSION || k->query == D3D11_QUERY_OCCLUSION_PREDICATE) g_occTests++; }
    else if (mine(c) && a) {
        ID3D11Query *q = NULL;
        if (SUCCEEDED(ID3D11Asynchronous_QueryInterface(a, &IID_ID3D11Query, (void **)&q))) {
            D3D11_QUERY_DESC d;
            ID3D11Query_GetDesc(q, &d);
            if (d.Query == D3D11_QUERY_OCCLUSION || d.Query == D3D11_QUERY_OCCLUSION_PREDICATE) g_occTests++;
            if ((k = noteNew(a, NOTE_QUERY))) k->query = d.Query;
            ID3D11Query_Release(q);
        }
    }
    if (k) k->bxAsk = k->bxGen = 0;              // the answer to an earlier question no longer counts
    if (g_bxUse && k && k->query == D3D11_QUERY_OCCLUSION && boxBegin(c, a)) return;
    if (BX.c) boxFlush();
    RV(c)->Begin(RC(c), a);
}
static void STDMETHODCALLTYPE hExecuteCommandList(Ctx *c, ID3D11CommandList *l, BOOL r) { JOB(c, EXECLIST, 0, 0, 0, RV(c)->ExecuteCommandList(RC(c), l, r)); }

// ---------- hooks: state ----------
static u64 hashOf(void *s) {
    u64 h = 0;
    UINT n = sizeof h;
    Note *k = s ? noteFind(s) : NULL;
    if (k) return k->hash;
    if (s && FAILED(ID3D11DeviceChild_GetPrivateData((ID3D11DeviceChild *)s, &GUID_ShaderHash, &n, &h))) h = 0;
    return h;
}
static void STDMETHODCALLTYPE hVSSet(Ctx *c, ID3D11VertexShader *s, ID3D11ClassInstance *const *i, UINT n) { if (mine(c)) { g_vs = hashOf(s); g_skVS = inSkip(g_vs); if (g_obWant) objVS(s); } RV(c)->VSSetShader(RC(c), s, i, n); }
static void STDMETHODCALLTYPE hPSSet(Ctx *c, ID3D11PixelShader *s, ID3D11ClassInstance *const *i, UINT n) { if (mine(c)) { g_ps = hashOf(s); g_skPS = inSkip(g_ps) || (g_restSkips && restSkip(g_ps)); if (g_mgWant) g_mgPs = mgKnownPs(g_ps); if (g_xAny) { g_ghostPs = idGhost(g_ps); if (g_xWant[XO_SPEC]) { spNew(); g_spec = spKnown(g_ps); } } ID3D11PixelShader *q = n ? NULL : restShader(g_ps); if (q) { g_restDrawn++; s = q; } } RV(c)->PSSetShader(RC(c), s, i, n); }
static void STDMETHODCALLTYPE hGSSet(Ctx *c, ID3D11GeometryShader *s, ID3D11ClassInstance *const *i, UINT n) { if (mine(c)) g_gs = hashOf(s); RV(c)->GSSetShader(RC(c), s, i, n); }
static void STDMETHODCALLTYPE hCSSet(Ctx *c, ID3D11ComputeShader *s, ID3D11ClassInstance *const *i, UINT n) { if (mine(c)) { g_cs = hashOf(s); g_skCS = inSkip(g_cs) || (g_restSkips && restSkip(g_cs)); } RV(c)->CSSetShader(RC(c), s, i, n); }

// What a target shows; asked once per view.
static Note *viewNote(ID3D11View *v) {
    Note *k = noteFind(v);
    if (k) return k;
    ID3D11Resource *r = NULL;
    D3D11_RESOURCE_DIMENSION dim;
    D3D11_TEXTURE2D_DESC t = { 0 };
    ID3D11View_GetResource(v, &r);
    if (!r) return NULL;
    ID3D11Resource_GetType(r, &dim);
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) ID3D11Texture2D_GetDesc((ID3D11Texture2D *)r, &t);
    if ((k = noteNew(v, NOTE_VIEW))) { k->res = r; k->dim = dim; k->w = t.Width; k->h = t.Height; k->fmt = t.Format; k->back = isBackBuffer(r); }
    ID3D11Resource_Release(r);                   // the view keeps it alive
    return k;
}
static void noteTargets(UINT n, ID3D11RenderTargetView *const *v, ID3D11DepthStencilView *d) {
    static int back;  // the game is drawing to its window
    int wasBack = back;
    back = 0;
    g_rtw = g_rth = g_rtfmt = g_nrt = 0;
    g_rtRes = NULL;
    g_hasDs = d != NULL;
    if (n > 8) n = 0;  // "keep the current targets"
    if (n && v && v[0]) {
        ID3D11Resource *b = NULL;
        Note *k = viewNote((ID3D11View *)v[0]);
        if (k) back = k->back; else ID3D11View_GetResource((ID3D11View *)v[0], &b);
        if (b) { back = isBackBuffer(b); ID3D11Resource_Release(b); }
    }
    if (wasBack && !back) {  // the old target is still set at this point
        if (g_monitor && g_fence && g_pending) sendMarker();  // so a freeze late in a frame is noticed too
        poolSweep();
        g_skFrame++;
        xFrame();
        if (g_seq - g_frameSeq >= 100 && g_depthClears) frameEnd();
        settingsFrame();
        rcFrame();
        if (g_toggles && !g_said) toggleLabel();
        if (D.window) D.window();
        settingsLabel();
    }
    g_backView = back ? v[0] : NULL;
    ID3D11View *view = NULL;
    for (UINT i = 0; v && i < n; i++)
        if (v[i]) { g_nrt++; if (!view) view = (ID3D11View *)v[i]; }
    if (!view) view = (ID3D11View *)d;
    if (!view) return;
    Note *k = viewNote(view);
    if (k) { if (g_nrt) g_rtRes = k->res; if (k->dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) { g_rtw = k->w; g_rth = k->h; g_rtfmt = k->fmt; } return; }
    ID3D11Resource *r = NULL;
    ID3D11View_GetResource(view, &r);
    if (!r) return;
    if (g_nrt) g_rtRes = r;
    D3D11_RESOURCE_DIMENSION dim;
    ID3D11Resource_GetType(r, &dim);
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
        D3D11_TEXTURE2D_DESC t;
        ID3D11Texture2D_GetDesc((ID3D11Texture2D *)r, &t);
        g_rtw = t.Width; g_rth = t.Height; g_rtfmt = t.Format;
    }
    ID3D11Resource_Release(r);
}
static void STDMETHODCALLTYPE hOMSet(Ctx *c, UINT n, ID3D11RenderTargetView *const *v, ID3D11DepthStencilView *d) { if (mine(c)) noteTargets(n, v, d); RV(c)->OMSetRenderTargets(RC(c), n, v, d); }
static void STDMETHODCALLTYPE hOMSetU(Ctx *c, UINT n, ID3D11RenderTargetView *const *v, ID3D11DepthStencilView *d, UINT us, UINT un, ID3D11UnorderedAccessView *const *u, const UINT *ic) { if (mine(c) && n <= 8) noteTargets(n, v, d); RV(c)->OMSetRenderTargetsAndUnorderedAccessViews(RC(c), n, v, d, us, un, u, ic); }
static void STDMETHODCALLTYPE hClearState(Ctx *c) { if (mine(c)) { g_vs = g_ps = g_gs = g_cs = 0; g_mgPs = 0; g_skVS = g_skPS = g_skCS = 0; if (g_obWant) objClear(); if (g_xWant[XO_SPEC]) { spNew(); g_spec = 0; } memset(g_psCb, 0, sizeof g_psCb); noteTargets(0, NULL, NULL); } RV(c)->ClearState(RC(c)); }

#include "merge.h"
#include "settings.h"
// ---------- hooks: shader creation ----------
static LONG64 shaderTick(void) { return D.shader ? qpc() : 0; }
static u64 noteShader(ID3D11DeviceChild *s, const void *code, SIZE_T len, char kind, LONG64 since) {
    u64 h = 0;
    if (len >= 20 && !memcmp(code, "DXBC", 4)) memcpy(&h, (const char *)code + 4, 8);
    if (!h) {
        h = 1469598103934665603ull;
        for (SIZE_T i = 0; i < len; i++) h = (h ^ ((const uint8_t *)code)[i]) * 1099511628211ull;
    }
    if (D.shader) D.shader(h, code, len, kind, since);
    h = rcSee(h, code, len, kind);                // the old name, when it is a shader we know in a new version of the game
    ID3D11DeviceChild_SetPrivateData(s, &GUID_ShaderHash, sizeof h, &h);
    { Note *k = noteFind(s); if (!k) k = noteNew(s, NOTE_SHADER); if (k) k->hash = h; }
    return h;
}
#define MAKER(Name, Type, kind) \
    static HRESULT STDMETHODCALLTYPE h##Name(ID3D11Device *d, const void *p, SIZE_T n, ID3D11ClassLinkage *l, Type **o) { \
        LONG64 q = shaderTick(); \
        HRESULT r = OD.Name((ID3D11Device3 *)d, p, n, l, o); \
        if (SUCCEEDED(r) && o && *o) noteShader((ID3D11DeviceChild *)*o, p, n, kind, q); \
        return r; }
MAKER(CreateVertexShader, ID3D11VertexShader, 'v')
static HRESULT STDMETHODCALLTYPE hCreatePixelShader(ID3D11Device *d, const void *p, SIZE_T n, ID3D11ClassLinkage *l, ID3D11PixelShader **o) {
    LONG64 q = shaderTick();
    HRESULT r = OD.CreatePixelShader((ID3D11Device3 *)d, p, n, l, o);
    if (SUCCEEDED(r) && o && *o) { u64 h = noteShader((ID3D11DeviceChild *)*o, p, n, 'p', q); if (ptHas(h)) ptSee(h, p, n); if (g_mgWant) mgShader(h, p, n); }
    return r;
}
MAKER(CreateGeometryShader, ID3D11GeometryShader, 'g')
MAKER(CreateComputeShader, ID3D11ComputeShader, 'c')

static HRESULT STDMETHODCALLTYPE hQueryInterface(Ctx *c, REFIID id, void **o) {
    HRESULT r = RV(c)->QueryInterface(RC(c), id, o);
    if (SUCCEEDED(r) && o && *o && (IsEqualGUID(id, &IID_ID3D11DeviceContext) || IsEqualGUID(id, &IID_ID3D11DeviceContext1) ||
        IsEqualGUID(id, &IID_ID3D11DeviceContext2) || IsEqualGUID(id, &IID_ID3D11DeviceContext3) || IsEqualGUID(id, &IID_ID3D11DeviceContext4)))
        *o = wrap(*o);
    return r;
}
#define GETTER(Name, Dev, Type) \
    static void STDMETHODCALLTYPE h##Name(Dev *d, Type **o) { OD.Name((ID3D11Device3 *)d, o); if (o) *o = wrap(*o); }
GETTER(GetImmediateContext, ID3D11Device, ID3D11DeviceContext)
GETTER(GetImmediateContext1, ID3D11Device1, ID3D11DeviceContext1)
GETTER(GetImmediateContext2, ID3D11Device2, ID3D11DeviceContext2)
GETTER(GetImmediateContext3, ID3D11Device3, ID3D11DeviceContext3)

static HRESULT STDMETHODCALLTYPE hCreateInputLayout(ID3D11Device *d, const D3D11_INPUT_ELEMENT_DESC *p, UINT n, const void *code, SIZE_T len, ID3D11InputLayout **o) {
    HRESULT r = OD.CreateInputLayout((ID3D11Device3 *)d, p, n, code, len, o);
    if (D.layout && SUCCEEDED(r) && o && *o) D.layout(p, n, *o);
    return r;
}
static HRESULT STDMETHODCALLTYPE hCreateTexture2D(ID3D11Device *d, const D3D11_TEXTURE2D_DESC *t, const D3D11_SUBRESOURCE_DATA *init, ID3D11Texture2D **o) {   // only the debug DLL wants to know
    LONG64 q = D.picture ? qpc() : 0;
    HRESULT r = OD.CreateTexture2D((ID3D11Device3 *)d, t, init, o);
    if (D.picture && SUCCEEDED(r) && t && o && *o) D.picture(t, init != NULL, *o, q);
    return r;
}

// ---------- installing the hooks ----------
typedef struct { size_t off; void *fn; } Hook;
#define H(m, f) { offsetof(ID3D11DeviceContextVtbl, m) / sizeof(void *), (void *)f }
static const Hook kCtx[] = {
    H(DrawIndexed, hDrawIndexed), H(Draw, hDraw), H(DrawIndexedInstanced, hDrawIndexedInstanced), H(DrawInstanced, hDrawInstanced),
    H(DrawAuto, hDrawAuto), H(DrawIndexedInstancedIndirect, hDrawIndexedInstancedIndirect), H(DrawInstancedIndirect, hDrawInstancedIndirect),
    H(Dispatch, hDispatch), H(DispatchIndirect, hDispatchIndirect), H(CopySubresourceRegion, hCopySubresourceRegion),
    H(CopyResource, hCopyResource), H(UpdateSubresource, hUpdateSubresource), H(CopyStructureCount, hCopyStructureCount),
    H(ClearRenderTargetView, hClearRTV), H(ClearUnorderedAccessViewUint, hClearUAVU), H(ClearUnorderedAccessViewFloat, hClearUAVF),
    H(ClearDepthStencilView, hClearDSV), H(GenerateMips, hGenerateMips), H(ResolveSubresource, hResolve), H(ExecuteCommandList, hExecuteCommandList),
    H(Map, hMap), H(GetData, hGetData), H(Begin, hBegin), H(VSSetShader, hVSSet), H(PSSetShader, hPSSet), H(GSSetShader, hGSSet), H(CSSetShader, hCSSet),
    H(Unmap, hUnmap), H(IASetVertexBuffers, hIASetVB), H(VSSetShaderResources, hVSSetSRV), H(CSSetShaderResources, hCSSetSRV), H(IASetInputLayout, hIASetIL), H(VSSetConstantBuffers, hVSSetCB), H(PSSetConstantBuffers, hPSSetCB),
    H(OMSetRenderTargets, hOMSet), H(OMSetRenderTargetsAndUnorderedAccessViews, hOMSetU), H(ClearState, hClearState), H(QueryInterface, hQueryInterface),
#undef H
#define H(m, f) { offsetof(ID3D11DeviceContext1Vtbl, m) / sizeof(void *), (void *)f }
    H(UpdateSubresource1, hUpdateSubresource1), H(VSSetConstantBuffers1, hVSSetCB1), H(PSSetConstantBuffers1, hPSSetCB1), H(DiscardResource, hDiscard), H(CopySubresourceRegion1, hCopySubresourceRegion1) };
#undef H
#define H(m, f) { offsetof(ID3D11Device3Vtbl, m) / sizeof(void *), (void *)f }
static const Hook kDev[] = { H(CreateVertexShader, hCreateVertexShader), H(CreatePixelShader, hCreatePixelShader),
    H(CreateGeometryShader, hCreateGeometryShader), H(CreateComputeShader, hCreateComputeShader),
    H(CreateBuffer, hCreateBuffer), H(CreateTexture2D, hCreateTexture2D), H(CreateInputLayout, hCreateInputLayout), H(CreateQuery, hCreateQuery),
    H(GetImmediateContext, hGetImmediateContext), H(GetImmediateContext1, hGetImmediateContext1),
    H(GetImmediateContext2, hGetImmediateContext2), H(GetImmediateContext3, hGetImmediateContext3) };

static int inRealDll(void *p) {
    HMODULE m = NULL;
    return GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)p, &m) && m == g_realDll;
}

// Windows may put its own function back into the table, so this is repeated regularly.
static int patch(void *obj, const Hook *h, int n, void **orig) {
    void **vt = *(void ***)obj;
    int changed = 0;
    for (int i = 0; i < n; i++) {
        void *cur = vt[h[i].off];
        if (cur == h[i].fn || !inRealDll(cur)) continue;
        orig[h[i].off] = cur;
        MemoryBarrier();
        DWORD old;
        if (VirtualProtect(&vt[h[i].off], sizeof(void *), PAGE_READWRITE, &old)) {
            InterlockedExchangePointer(&vt[h[i].off], h[i].fn);
            VirtualProtect(&vt[h[i].off], sizeof(void *), old, &old);
            changed++;
        }
    }
    return changed;
}

// ---------- the optional debug DLL ----------
static const DbgHost kHost = { DEBUG_API, sizeof(DbgHost), g_dir, g_ini,
#define X(t, n, a) &n,
    SHARED(X)
#undef X
    objOff, optionSet, optionsDone, label, gemTest };
static void debugLoad(void) {
    char path[MAX_PATH + 32];
    HMODULE me;
    snprintf(path, sizeof path, "%s\\debug.dll", g_dir);
    HMODULE m = LoadLibraryA(path);
    if (!m) return;
    DebugAttachFn f = (DebugAttachFn)(void *)GetProcAddress(m, "DebugAttach");
    DbgHooks h = { 0 };
    if (!f || !f(&kHost, &h)) { FreeLibrary(m); return; }
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)(void *)f, &me);   // stays until the end
    D = h;
}

// ---------- watchdog ----------
// Puts the device hooks back when Windows has removed them, and notices when the chip is stuck.
static DWORD WINAPI watch(LPVOID unused) {
    (void)unused;
    u64 last = 0;
    double lastMove = now(), nextPatch = 0;
    int stalled = 0, dead = 0, repatched = 0;
    for (;;) {
        Sleep(4);
        gemLook();
        EnterCriticalSection(&g_stateLock);
        if (g_dev && g_ctx4 && now() > nextPatch) {
            int n = patch(g_dev, kDev, sizeof kDev / sizeof *kDev, (void **)&OD);
            if (n && repatched++ < 20) logf_("Device hooks restored: %d", n);
            nextPatch = now() + 0.05;
        }
        if (g_fence) {
            u64 v = ID3D11Fence_GetCompletedValue(g_fence);
            u64 sent = (u64)g_marker;
            double t = now();
            if (v == UINT64_MAX) {
                if (!dead && D.stalled) D.stalled("DEVICE LOST", last);
                dead = 1;
            } else {
                if (v < last) { last = v; stalled = 0; dead = 0; }
                if (v != last) {
                    if (stalled) logf_("GPU went on after %.0f ms, marker %llu", (t - lastMove) * 1000, (unsigned long long)v);
                    stalled = 0;
                    last = v;
                    lastMove = t;
                } else if (v >= sent) {
                    lastMove = t;
                } else if (!stalled && (t - lastMove) * 1000 > g_stallMs) {
                    stalled = 1;
                    guard(last);
                    if (D.stalled) D.stalled("GPU STALLED", last);
                }
            }
        }
        LeaveCriticalSection(&g_stateLock);
        if (D.watchdog) D.watchdog(last);
    }
    return 0;
}

static void *unwrap(void *p) {
    return (char *)p >= (char *)g_wraps && (char *)p < (char *)(g_wraps + 64) ? (void *)((Wrap *)p)->real : p;
}

static void attach(ID3D11Device *dev, ID3D11DeviceContext **pctx) {
    ID3D11DeviceContext *ctx = unwrap(*pctx);  // Windows may already have fetched it through our hook
    ID3D11Device3 *d3 = NULL;
    ID3D11Device5 *d5 = NULL;
    ID3D11DeviceContext4 *c4 = NULL;
    ID3D11Fence *f = NULL;
    ID3D11Device_QueryInterface(dev, &IID_ID3D11Device3, (void **)&d3);
    HRESULT r1 = ID3D11Device_QueryInterface(dev, &IID_ID3D11Device5, (void **)&d5);
    HRESULT r2 = ID3D11DeviceContext_QueryInterface(ctx, &IID_ID3D11DeviceContext4, (void **)&c4);
    HRESULT r3 = d5 && c4 ? ID3D11Device5_CreateFence(d5, 0, D3D11_FENCE_FLAG_NONE, &IID_ID3D11Fence, (void **)&f) : E_NOINTERFACE;
    if (d5) ID3D11Device5_Release(d5);
    if (d3) ID3D11Device3_Release(d3);
    int sameObject = (void *)d3 == (void *)dev && (void *)c4 == (void *)ctx;
    if (!f || !sameObject) {
        logf_("Add-on off for this device: device5 %08lx context4 %08lx fence %08lx same object %d", r1, r2, r3, sameObject);
        if (f) ID3D11Fence_Release(f);
        if (c4) ID3D11DeviceContext4_Release(c4);
        return;
    }
    EnterCriticalSection(&g_stateLock);
    ID3D11Fence *of = g_fence;
    ID3D11DeviceContext4 *oc = g_ctx4;
    if (!OD.CreateVertexShader) {
        OD = *d3->lpVtbl;
        memcpy(g_wrapVt, g_thunks, sizeof g_wrapVt);
        for (size_t i = 0; i < sizeof kCtx / sizeof *kCtx; i++) g_wrapVt[kCtx[i].off] = kCtx[i].fn;
        boxSetup();
    }
    g_marker = 0;
    memset(g_alone, 0, sizeof g_alone);
    g_markSeq = g_seq;
    g_pending = 0;
    g_vs = g_ps = g_gs = g_cs = 0;
    g_skVS = g_skPS = g_skCS = 0;
    g_fence = f;
    g_ctx4 = c4;
    g_ctx = ctx;
    g_dev = d3;
    int m = patch(d3, kDev, sizeof kDev / sizeof *kDev, (void **)&OD);
    *pctx = wrap(ctx);
    LeaveCriticalSection(&g_stateLock);
    if (of) ID3D11Fence_Release(of);
    if (oc) ID3D11DeviceContext4_Release(oc);
    logf_("Device %p context %p, new device hooks %d", dev, ctx, m);
    vvSetup();
    static LONG started;
    if (!InterlockedExchange(&started, 1)) {
        CreateThread(NULL, 0, watch, NULL, 0, NULL);
    }
    if (D.device) D.device();
}

HRESULT WINAPI Traced_D3D11CreateDevice(IDXGIAdapter *a, D3D_DRIVER_TYPE t, HMODULE sw, UINT fl, const D3D_FEATURE_LEVEL *l, UINT nl,
                                        UINT sdk, ID3D11Device **dev, D3D_FEATURE_LEVEL *got, ID3D11DeviceContext **ctx) {
    static PFN_D3D11_CREATE_DEVICE real;
    if (!real) real = (PFN_D3D11_CREATE_DEVICE)(void *)GetProcAddress(g_realDll, "D3D11CreateDevice");
    HRESULT r = real(a, t, sw, fl, l, nl, sdk, dev, got, ctx);
    setup();
    logf_("D3D11CreateDevice flags %x -> %08lx", fl, r);
    if (SUCCEEDED(r) && dev && *dev && ctx && *ctx) attach(*dev, ctx);
    return r;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID x) {
    (void)x;
    if (why == DLL_PROCESS_ATTACH) {
        g_self = h;
        InitializeCriticalSection(&g_stateLock);
        QueryPerformanceFrequency(&g_freq);
        QueryPerformanceCounter(&g_start);
        wchar_t p[MAX_PATH];
        GetSystemDirectoryW(p, MAX_PATH - 12);
        wcscat(p, L"\\d3d11.dll");
        g_realDll = LoadLibraryW(p);
        if (!g_realDll) return FALSE;
        for (int i = 0; i < g_exportCount; i++) g_real[i] = (void *)GetProcAddress(g_realDll, g_exportNames[i]);
    } else if (why == DLL_THREAD_ATTACH) gemNewThread(); else if (why == DLL_PROCESS_DETACH) NT.off = 1;
    return TRUE;
}
