// The connection to an optional second DLL, perf_addon\debug.dll, that can log, measure and record. This add-on works the same without it: every hook below is
// NULL then, and nothing is logged. The second DLL gets pointers to the variables in SHARED and to a few functions, and fills in the hooks it wants.
// Both sides must be built from the same version of this file (DEBUG_API and the size of DbgHost are compared).
#ifndef DEBUG_API_H
#define DEBUG_API_H
#include <windows.h>
#include <d3d11_4.h>
#include <stdarg.h>
#include <stdint.h>
typedef uint64_t u64;
typedef uint32_t u32;
#define DEBUG_API 5

// Kinds of jobs for the graphics chip.
enum { DRAW, DRAWIDX, DRAWINST, DRAWIDXINST, DRAWAUTO, DRAWIDXIND, DRAWIND, DISPATCH, DISPATCHIND, COPYREG, COPYRES,
       UPDATE, COPYCOUNT, CLEARRTV, CLEARUAVU, CLEARUAVF, CLEARDSV, GENMIPS, RESOLVE, EXECLIST };
#define SLOTS 160                 // functions of a device context
#define CAPS 4
// Options that leave out or shorten work (extra.h, idle.h, spec.h).
enum { XO_CLEAR, XO_STRAIGHT, XO_GHOST, XO_PLAIN, XO_MOTION, XO_SUN, XO_SKY, XO_GLASS, XO_PYRAMID, XO_SPEC, XO_N };

// A job the add-on does itself, in place of jobs of the game.
typedef struct { u32 type, a, b, c; u64 ps, cs; u32 w, h, fmt; } OwnJob;

// X(type, name, array size)
#define SHARED(X) \
    /* the device and what the game has set */ \
    X(ID3D11Device3 *, g_dev, ) X(ID3D11DeviceContext *, g_ctx, ) X(ID3D11DeviceContext4 *, g_ctx4, ) X(ID3D11Device3Vtbl, OD, ) \
    X(u64, g_vs, ) X(u64, g_ps, ) X(u64, g_gs, ) X(u64, g_cs, ) X(u32, g_rtw, ) X(u32, g_rth, ) X(u32, g_rtfmt, ) X(u32, g_nrt, ) X(u32, g_hasDs, ) \
    X(ID3D11RenderTargetView *, g_backView, ) X(void *, g_rtRes, ) X(int, g_drawBase, ) X(UINT, g_drawFirstInst, ) \
    /* where we are: jobs, frames, freeze markers */ \
    X(u64, g_seq, ) X(u64, g_frame, ) X(u64, g_frameSeq, ) X(volatile LONG64, g_marker, ) X(LARGE_INTEGER, g_freq, ) X(LARGE_INTEGER, g_start, ) \
    /* wishes of the debug DLL: look 1: call look(), 2: also don't combine draws; seeAll: also report writes to settings buffers; recording: whole frames; keep256: draw pictures of 256x256 always */ \
    X(int, g_look, ) X(int, g_seeAll, ) X(int, g_recording, ) X(int, g_keep256, ) \
    /* switches: what is on now, what the settings say (Want) */ \
    X(int, g_lightOn, ) X(int, g_lampOn, ) X(int, g_gemOn, ) X(int, g_fuOn, ) X(int, g_pbOn, ) X(int, g_rfOn, ) X(int, g_restOn, ) X(int, g_fxOn, ) \
    X(int, g_vvOn, ) X(int, g_vvWant, ) X(int, g_rbOn, ) X(int, g_rbWant, ) X(int, g_bxOn, ) X(int, g_bxUse, ) X(int, g_mgOn, ) X(int, g_mgWant, ) X(int, g_skinOn, ) X(int, g_skinWant, ) \
    X(int, g_obOn, ) X(int, g_obWant, ) X(int, g_xOn, [XO_N]) X(int, g_xWant, [XO_N]) X(int, g_xAny, ) X(int, g_noFlush, ) X(int, g_coreWant, ) X(int, g_fixReset, ) X(u64, g_light, ) X(int, g_toggles, ) X(int, g_toggleOn, ) X(int, g_toggleSecs, ) X(u64, g_toggleSteps, ) X(char, g_toggleText, [64]) \
    X(int, g_capEvery, ) X(int, g_capSkip, [CAPS]) X(int, g_capAny, ) X(int, g_capSize, [CAPS]) X(int, g_capSizes, ) \
    /* counters; the debug DLL sets them back */ \
    X(u64, g_capFrames, [CAPS]) X(u64, g_capDraws, [CAPS]) X(u64, g_skipped, ) X(u64, g_lightSeen, ) X(u64, g_batches, ) X(u64, g_batched, ) X(u64, g_single, ) \
    X(u64, g_lampFast, ) X(u64, g_lampQuick, ) X(u64, g_lampOwn, ) X(u64, g_stoneQuick, ) X(u64, g_stoneNew, ) X(u64, g_stoneOwn, ) \
    X(u64, g_occTests, ) X(u64, g_restDone, ) X(u64, g_restDrawn, ) X(u64, g_fuCount, ) X(u64, g_fuBytes, ) X(u64, g_rfFast, ) X(u64, g_rfOwn, ) \
    X(u64, g_pbNew, ) X(u64, g_pbAgain, ) X(u64, g_pbOther, ) X(u64, g_pbQNew, ) X(u64, g_pbQAgain, ) X(u32, g_pbLive, ) X(u64, g_rbNew, ) X(u64, g_rbAgain, ) X(u64, g_vvAsked, ) X(volatile LONG, g_vvN, ) \
    X(u64, g_xClears, ) X(u64, g_xPassed, ) X(u64, g_xCopied, ) X(u64, g_idGhost, ) X(u64, g_idPlain, ) X(u64, g_idSun, ) X(u64, g_idSky, ) X(u64, g_idGlass, ) X(u64, g_spDraws, ) X(u64, g_spShort, ) \
    X(u64, g_ntWrites, ) X(u64, g_ntSame, ) X(volatile LONG, g_ntLive, ) X(u64, g_markers, ) \
    X(u64, g_skNow, ) X(u64, g_skLate, ) X(u64, g_skLeft, ) X(u64, g_skOwn, ) X(u64, g_skGone, ) X(u64, g_skViews, ) X(u64, g_skCopied, ) X(u64, g_skCaught, ) X(u64, g_skSent, ) X(u64, g_skGrp, [4]) \
    X(int, g_skLive, ) X(int, g_skBones, ) X(int, g_skCbs, ) \
    X(u64, g_obQuick, ) X(u64, g_obOwn, ) X(u64, g_obRuns, ) X(u64, g_obLen, ) X(u64, g_obClip, ) X(u64, g_obHid, ) X(u64, g_obSeen, ) X(u64, g_obChecks, ) X(u64, g_obWrong, ) \
    X(u64, g_bxKept, ) X(u64, g_bxRuns, ) X(u64, g_bxAll, ) X(u64, g_bxSingle, ) X(u64, g_bxIn, ) X(u64, g_bxDraws, ) X(u64, g_bxOpened, ) X(u64, g_bxExtra, ) X(u64, g_bxNew, ) X(u64, g_bxPlain, ) X(u64, g_bxT, ) X(u32, g_bxEnd, [SLOTS]) \
    X(u64, g_mgHeld, ) X(u64, g_mgDraws, ) X(u64, g_mgRuns, ) X(u64, g_mgPlain, ) X(u64, g_mgT, ) X(u32, g_mgEnd, [SLOTS]) \
    X(int, g_coreOn, ) X(int, g_coreState, ) X(u64, g_coreOwnMask, )

typedef struct {
    u32 version, size;
    const char *dir, *ini;        // the folder perf_addon, the settings of this add-on
#define X(t, n, a) t (*n) a;
    SHARED(X)
#undef X
    void (*objOff)(void);         // puts the game's own vertex shader back
    int (*optionSet)(const char *key, int on);     // an option (NULL: all): off, or as set; 0: unknown, or off in the settings. Then optionsDone (toggle.h)
    void (*optionsDone)(void);
    void (*label)(const char *text, const FLOAT color[4]);
    int (*gemTest)(int cores, int threads);                // threads that compute gems (gems.h): may they use the drawing core; how many at least, from the next load on. 0: that number can't be changed
} DbgHost;

typedef struct {
    void (*log)(const char *fmt, va_list a);
    void (*device)(void);                                                       // a new device was taken over
    void (*shader)(u64 hash, const void *code, size_t len, char kind, LONG64 since);   // the game made a shader; any thread
    void (*picture)(const D3D11_TEXTURE2D_DESC *d, int filled, ID3D11Texture2D *t, LONG64 since);   // and a texture; any thread
    void (*layout)(const D3D11_INPUT_ELEMENT_DESC *p, UINT n, ID3D11InputLayout *l);
    int (*enter)(void); void (*leave)(void);                                    // around calls that use the context
    void (*look)(u32 type, u32 a, u32 b, u32 c);                                // a job of the game, before the add-on changes anything; only with g_look
    void (*job)(u32 type, u32 a, u32 b, u32 c);                                 // it is about to be sent; everything is set
    void (*called)(void);                                                       // it was sent
    void (*jobEnd)(u32 type);                                                   // and what the add-on had changed is put back
    void (*own)(const OwnJob *j); void (*ownEnd)(void);                         // the same for a job of the add-on
    void (*indirect)(int skipped);
    void (*marker)(LONG64 since);                                               // a freeze marker was sent; since: when that began
    void (*mapped)(ID3D11Resource *r, D3D11_MAP kind, LONG64 since);
    void (*left)(u32 type, u32 a, u32 b, u32 c);                                // a draw of a second view was left out (visual_second_view_less_often)
    void (*copied)(ID3D11Resource *to, ID3D11Resource *from);
    void (*asked)(ID3D11Asynchronous *a, HRESULT r, LONG64 since);              // the game asked for a result of the chip
    int (*upload)(ID3D11Resource *r, u32 sub, const D3D11_BOX *b, const void *p, u32 row, u32 depth);   // 1: wants to time it
    void (*lights)(ID3D11Buffer **cb, const UINT *first, int n);                // the lights of the fast light, before they are drawn
    void (*dirty)(ID3D11Resource *r); void (*dirtyView)(ID3D11View *v);         // with g_recording: contents change without a reported job
    void (*clear)(ID3D11View *v, const void *value, UINT flags, FLOAT depth, UINT stencil);
    void (*args)(ID3D11Buffer *b);                                              // where the next indirect job gets its numbers
    void (*frame)(void);                                                        // a frame with a 3D scene is finished
    void (*window)(void);                                                       // the game has drawn to its window, in menus too
    void (*watchdog)(u64 done);                                                 // every 4 ms on a thread of its own; done: last marker the chip has passed
    void (*stalled)(const char *why, u64 done);
} DbgHooks;
typedef int (*DebugAttachFn)(const DbgHost *h, DbgHooks *d);                    // exported by debug.dll as "DebugAttach"; 0: doesn't fit
#endif
