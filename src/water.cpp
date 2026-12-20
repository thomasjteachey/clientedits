// water.cpp - Forever-style water for the 3.3.5a world (the centurionWater
// switch, on the Video > Effects > Centurion World page). [Water].
//
// WHAT IT DOES
//   The client still draws its own liquid, unchanged; this pass draws over it.
//   Around the world's liquid call (0x4F9170):
//     1. at the first liquid draw of the frame: the frame so far (everything
//        opaque, the lighting pass included) is copied to a texture, and the
//        depth buffer is copied twice: into an R32F texture (the floor under
//        the water) and into our own INTZ depth buffer;
//     2. every liquid draw is drawn once more, with the game's own shaders and
//        state, into a class mask (water / ocean / magma+slime, one channel
//        each, told apart by the draw's pixel shader) and into our depth buffer
//        (depth writes on, colour of the game's shader thrown away), so we get
//        the nearest liquid surface per pixel without touching the game's depth;
//     3. after the call: the frame (now with the client's water) is copied, and
//        one full-screen draw rebuilds every liquid pixel (water_shaders.hlsl)
//        the way WoW Forever's own liquid shader does (docs/FOREVER_WATER.md):
//        refraction of the floor pushed by the waves, the zone's shallow ->
//        deep colour laid over it at the light's shallow -> deep opacity,
//        screen-space reflections (the sky where the ray leaves the screen)
//        leaning to the water's colour and
//        weighted by 0.1 + 0.5 (1 - N.V)^2, a broad sun highlight, foam added
//        along the shore and an edge that fades in with depth. Far water fades
//        back to the client's own (its fog is in it). Magma and slime keep the
//        client's look, with a soft edge and a dull glint.
//   Fixed-function liquid (no pixel shader) is left stock.
//
// RIPPLES AND WAKES ([Water] Wakes, centurionWakes)
//   Once a frame the visible units within 60 yd are walked; one the client's own
//   world query puts in water drops ring ripples as it moves (and a faint one
//   now and then when still). The composite adds them to the surface's waves,
//   keeping each to the water level it was made on.
//
// UNDER WATER ([Water] Underwater, centurionUnderwater; its own switch)
//   With the camera under water the client takes another path and calls the
//   liquid pass from 0x4F91B0; that call is hooked too. The same snapshot and
//   mask, then PS_Under over the whole viewport: the surface from below
//   (Snell's window), caustics on the floor, a depth haze in the game's own
//   under-water fog colour and a slight shimmer. A frame with no surface in
//   view takes its snapshot after the pass.
//
// SWITCH
//   Runs while the master centurionGraphics (lighting.cpp's CVar, polled every
//   250 ms; [Lighting] Enabled before it exists) AND [Water] Enabled are on
//   (under water: [Water] Underwater instead).
//   [Water] Enabled / Reflections / Waves come from the Centurion World page
//   (gfxoptions.cpp writes the CVars centurionWater, centurionWaterReflections,
//   centurionWaterWaves to them); re-read when the ini changes. Off = stock water,
//   and our targets are released. [Water] Hooks = 0 leaves the call site alone.
//   [Water] Debug = 1 shows the class mask, 2 thickness / depth / foam,
//   3 the client's own coverage / our shore fade / calm.
//
// WOW.EXE 3.3.5a 12340 ADDRESSES (read statically 2026-12-19, docs/WATER_RE.md)
//   0x004F9170  `call 0x77F020` in the world orchestrator 0x4F8EA0: the liquid
//               pass (0x77F020 jmp 0x790A80: the liquid renderer 0x8A2240 with
//               the camera 0xCD8F5C when [0xCD774C] & 0x1000000, then 0x79D5E0).
//               Re-pointed to LiquidThunk: arm, the original, composite.
//               The camera-under-water order calls it from 0x4F91B0 instead:
//               re-pointed to UnderThunk, the same steps with PS_Under.
//   0x004D4B30  ClntObjMgrEnumVisibleObjects(cb, arg), 0x004D4DB0 ObjectPtr;
//               a unit's position at +0x798; +0xB8 its world query, +0x7C & 0x20
//               = in liquid, +0x80 the surface height (what 0x77F1E0 returns to
//               the swim update 0x730D10; docs/WORLD_QUERY_LIQUID_OUTDOORS_RE.md).
//   0x00D44C0C  CGxShader* psLiquidWater       (CMaterialWater ctor 0x8A3F70)
//   0x00D44BF8  CGxShader* psLiquidWaterNoSpec (CMaterialWaterNoSpec 0x8A4070)
//   0x00D44C20  CGxShader* psLiquidProcWater%s (CMaterialProcWater 0x8A3E40;
//               the procedural ocean / WMO water)
//   0x00D44BF0  CGxShader* psLiquidMagma       (CMaterialMagma 0x8A4190;
//               magma and slime)
//               Each is created by CGxDevice vtable +0x110 (out, type 4 = pixel,
//               path, name, 1). The IDirect3DPixelShader9* sits inside the
//               CGxShader; its offset is found at run time (the first liquid
//               draw's shader, searched for in the four objects) and logged.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "water.h"
#include "water_shaders.h"
#include "gfxoptions.h"
#include "framecheck.h"

// ------------------------------------------------------------------ client ABI
static const DWORD kSiteLiquid       = 0x004F9170;
static const DWORD kSiteUnder        = 0x004F91B0;
static const DWORD kEnumVisible      = 0x004D4B30;
static const BYTE  kEnumSig[]        = { 0x55, 0x8B, 0xEC, 0xA1, 0xBC, 0x39, 0xD4, 0x00 };
static const DWORD kObjectPtr        = 0x004D4DB0;
static const BYTE  kObjectPtrSig[]   = { 0x55, 0x8B, 0xEC, 0x64, 0x8B, 0x0D, 0x2C };
static const DWORD kTypeMaskUnit     = 0x08;
static const DWORD kOff_Pos          = 0x798;
static const DWORD kOff_Query        = 0xB8;
static const DWORD kOff_QueryFlags   = 0x7C;
static const DWORD kOff_QuerySurface = 0x80;
#define kFogColorAt    0x00D38B8C
static const DWORD kLiquidPass       = 0x0077F020;
static const BYTE  kLiquidPassSig[]  = { 0xE9, 0x5B, 0x1A, 0x01, 0x00 };   // jmp 0x790A80
static const DWORD kGxDevicePtr      = 0x00C5DF88;
static const DWORD kGx_D3DDevice     = 0x397C;
static const DWORD kGx_DepthRange    = 0xF80;
static const DWORD kGx_Projection    = 0xF88;
static const DWORD kGx_ViewIndex     = 0x1AF8;
static const DWORD kGx_ViewBase      = 0x1B00;
static const DWORD kGx_ViewStride    = 64;
static const DWORD kGx_ViewDepth     = 64;
#define kViewGlobal    ((const float*)0x00ADF5E8)
#define kProjGlobal    ((const float*)0x00ADF628)
#define kCameraPos     ((const float*)0x00CD8F5C)
#define kLightInfoPtr  0x00CE04A8
static const DWORD kLight_Dir        = 0x7C;
static const DWORD kAmbientColorAt   = 0x00D38BD4;
static const DWORD kDirectColorAt    = 0x00D38BD8;
// LightIntBand 14..17: ocean shallow / deep, river shallow / deep (D3DCOLOR).
// The liquid material reads them as [0xD38B00 + 0x10C + i*4] / [+0x110 + i*4]
// (0x8A2C9E, 0x8A2B05) and blends them by depth into its colour table.
static const DWORD kLiquidColorsAt   = 0x00D38C0C;
static const DWORD kFogStartAt       = 0x00D38B90;
static const DWORD kFogEndAt         = 0x00D38B94;
#define kWorldFramePtr 0x00B7436C
static const DWORD kWf_FarClip       = 0xB14;
static const DWORD kCVarLookup       = 0x00767460;
static const BYTE  kCVarLookupSig[]  = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x85, 0xC0 };
static const int   kCVarValue        = 0x28;
static const char  kMasterCVar[]     = "centurionGraphics";
static const int   kVtReset          = 16;

// the liquid pixel shaders: CGxShader** and the class each draws
enum { kClassLake = 0, kClassOcean = 1, kClassMagma = 2, kClasses = 3 };
static const DWORD kLiquidPs[4]    = { 0x00D44C0C, 0x00D44BF8, 0x00D44C20, 0x00D44BF0 };
static const int   kLiquidClass[4] = { kClassLake, kClassLake, kClassOcean, kClassMagma };
static const char* kLiquidName[4]  = { "psLiquidWater", "psLiquidWaterNoSpec", "psLiquidProcWater", "psLiquidMagma" };
static const DWORD kClassChannel[kClasses] = { D3DCOLORWRITEENABLE_RED, D3DCOLORWRITEENABLE_GREEN,
                                               D3DCOLORWRITEENABLE_BLUE };

typedef void*   (__cdecl*  CVarLookup_t)(const char* name);
typedef HRESULT (__stdcall* Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
static const D3DFORMAT kIntz = (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z');
static const GUID kIidTexture = { 0x85c31227, 0x3de5, 0x4f00, { 0x9b, 0x3a, 0xf1, 0x1a, 0xc3, 0x8c, 0x18, 0xb5 } };

// ------------------------------------------------------------------ settings
static int   g_hooks       = 1;
static int   g_master      = 0;        // [Lighting] Enabled until the CVar is there
static int   g_enabled     = 1;        // [Water] Enabled (centurionWater)
static int   g_reflections = 1;
static float g_waves       = 1.0f;
static float g_fadeStart   = 0.3f;     // of the far clip: our water fades back to the client's
static float g_fadeEnd     = 0.6f;
static int   g_debug       = 0;
static int   g_underOn     = 1;        // [Water] Underwater (centurionUnderwater)
static int   g_wakes       = 1;        // [Water] Wakes (centurionWakes)
static float g_caustics    = 1.0f;
static float g_underFog    = 0.022f;   // absorption per yard under water
static char  g_dir[MAX_PATH];
static char  g_ini[MAX_PATH];
static FILETIME g_iniTime;

// ------------------------------------------------------------------ state
static bool  g_installed = false;
static bool  g_failed    = false;
static bool  g_active    = false;      // the master switch, polled
static bool  g_cvarOk    = false;
static DWORD g_nextPoll  = 0, g_nextIni = 0;
static bool  g_armed     = false;      // inside the liquid call, effect on
static bool  g_busy      = false;      // our own device calls
static bool  g_snapped   = false;      // this frame's copies are made
static bool  g_skipFrame = false;      // something did not fit: stock this frame
static bool  g_covUnknown = false;     // a liquid draw this frame did not blend by its alpha: no shore fade
static bool  g_sepAlpha = false;       // the device blends alpha apart from colour
static bool  g_saidBlend = false;
static int   g_liquidDraws[kClasses];
static int   g_psOff     = -1;         // the D3D shader's offset in a CGxShader (-1 = not found yet)
static void* g_psNow[4];
static DWORD g_misses    = 0;
static bool  g_saidMiss  = false, g_saidRun = false, g_saidDepth = false, g_saidTarget = false;
static DWORD g_frames    = 0;

// Ripples: where units moved through water.
struct WakeUnit { unsigned __int64 guid; float x, y, z, surface; };
struct Ripple { float x, y, z; DWORD born; float strength; };
struct WakeTrack { unsigned __int64 guid; float x, y; DWORD seen, dropped; float dx, dy; };
static const int   kRipples      = 32;
static const int   kTracks       = 48;
static const DWORD kRippleLifeMs = 2500;
static Ripple    g_rip[kRipples];
static WakeTrack g_track[kTracks];
static int       g_ripNext = 0;
static bool      g_unitsOk = false;    // the unit walk's functions are where expected
static bool      g_underMode = false;  // this liquid call is the under-water one
static bool      g_saidUnder = false;

struct Frame {
    float view[16], proj[16];
    float v2w[16];
    float depthA, depthB, farLimit;
    float sunV[3], sunW;              // toward the sun (view), glint strength
    float sunCol[3], amb[3], murk[3];
    float liquid[4][3];               // ocean shallow, ocean deep, river shallow, river deep
    bool  liquidOk;                   // the zone's water colours were read (else the client's frame is used)
    float fogStart, fogEnd;           // the world's fog (yards); 1e9 = none
    D3DVIEWPORT9 vp;
};
static Frame g_fr;

static IDirect3DDevice9*            g_dev      = NULL;
static IDirect3DTexture9*           g_sceneTex = NULL;   // the frame before the liquid
static IDirect3DSurface9*           g_sceneSurf = NULL;
static IDirect3DTexture9*           g_stockTex = NULL;   // the frame after the client's liquid
static IDirect3DSurface9*           g_stockSurf = NULL;
static IDirect3DTexture9*           g_opaqueTex = NULL;  // R32F depth before the liquid
static IDirect3DSurface9*           g_opaqueSurf = NULL;
static IDirect3DTexture9*           g_depthTex = NULL;   // our INTZ: that depth + the liquid surfaces
static IDirect3DSurface9*           g_depthSurf = NULL;
static IDirect3DTexture9*           g_maskTex  = NULL;   // class mask
static IDirect3DSurface9*           g_maskSurf = NULL;
static UINT                         g_w = 0, g_h = 0;
static D3DFORMAT                    g_fmt = D3DFMT_UNKNOWN;
static IDirect3DStateBlock9*        g_state = NULL;
static IDirect3DVertexDeclaration9* g_decl = NULL;
static IDirect3DVertexShader9*      g_vs = NULL;
static IDirect3DPixelShader9*       g_psCopy = NULL;
static IDirect3DPixelShader9*       g_psWater = NULL;
static IDirect3DPixelShader9*       g_psUnder = NULL;
static IDirect3DTexture9*           g_waveTex = NULL;    // managed: survives Reset
static IDirect3DSurface9*           g_gameRT = NULL;     // held from the snapshot to the composite
static IDirect3DSurface9*           g_gameDS = NULL;
static Reset_t                      g_realReset = NULL;
static DWORD                        g_frameOrig = kLiquidPass;

// ------------------------------------------------------------------ helpers
static void Log(const char* fmt, ...)
{
    char path[MAX_PATH];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "%sAnimSpeedFix.log", g_dir);
    char msg[640];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf_s(msg, sizeof(msg) - 2, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strlen(msg);
    char line[760];
    int len = _snprintf_s(line, sizeof(line), _TRUNCATE, "[water pid%lu] %s\r\n", GetCurrentProcessId(), msg);
    if (len < 0) return;
    HANDLE h = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w;
    WriteFile(h, line, (DWORD)len, &w, NULL);
    CloseHandle(h);
}

static bool Readable(const void* p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!p || !VirtualQuery(p, &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return (SIZE_T)((const BYTE*)p - (const BYTE*)mbi.BaseAddress) + n <= mbi.RegionSize;
}

static bool Sig(DWORD at, const BYTE* sig, size_t n, const char* what)
{
    if (Readable((const void*)at, n) && memcmp((const void*)at, sig, n) == 0)
        return true;
    Log("disabled: signature mismatch for %s at 0x%08X", what, at);
    return false;
}

static bool CallTargets(DWORD site, DWORD expect)
{
    return Readable((void*)site, 5) && *(BYTE*)site == 0xE8 &&
           site + 5 + *(LONG*)(site + 1) == expect;
}

static bool WriteCall(DWORD site, void* to)
{
    DWORD old = 0;
    if (!VirtualProtect((void*)site, 5, PAGE_EXECUTE_READWRITE, &old))
        return false;
    *(BYTE*)site = 0xE8;
    *(LONG*)(site + 1) = (LONG)((DWORD)to - (site + 5));
    VirtualProtect((void*)site, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, 5);
    return true;
}

static float IniFloat(const char* key, float def, float lo, float hi)
{
    char buf[64], defs[32];
    _snprintf_s(defs, sizeof(defs), _TRUNCATE, "%g", def);
    GetPrivateProfileStringA("Water", key, defs, buf, sizeof(buf), g_ini);
    float v = (float)atof(buf);
    if (!(v >= lo)) v = lo;
    if (v > hi) v = hi;
    return v;
}

static bool IniTime(FILETIME& t)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(g_ini, GetFileExInfoStandard, &a)) return false;
    t = a.ftLastWriteTime;
    return true;
}

static void ReadSettings()
{
    g_enabled     = GetPrivateProfileIntA("Water", "Enabled", 1, g_ini) != 0;
    g_reflections = GetPrivateProfileIntA("Water", "Reflections", 1, g_ini) != 0;
    g_waves       = IniFloat("Waves", 1.0f, 0.0f, 2.0f);
    g_fadeStart   = IniFloat("FadeStart", 0.3f, 0.05f, 1.0f);
    g_fadeEnd     = IniFloat("FadeEnd", 0.6f, 0.06f, 1.0f);
    if (g_fadeEnd <= g_fadeStart) g_fadeEnd = g_fadeStart + 0.01f;
    g_debug       = GetPrivateProfileIntA("Water", "Debug", 0, g_ini);
    g_underOn     = GetPrivateProfileIntA("Water", "Underwater", 1, g_ini) != 0;
    g_wakes       = GetPrivateProfileIntA("Water", "Wakes", 1, g_ini) != 0;
    g_caustics    = IniFloat("Caustics", 1.0f, 0.0f, 2.0f);
    g_underFog    = IniFloat("UnderwaterFog", 0.022f, 0.0f, 0.2f);
}

void Water_LoadSettings(const char* dir)
{
    strcpy_s(g_dir, sizeof(g_dir), dir ? dir : "");
    _snprintf_s(g_ini, sizeof(g_ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);
    g_hooks  = GetPrivateProfileIntA("Water", "Hooks", 1, g_ini);
    g_master = GetPrivateProfileIntA("Lighting", "Enabled", 0, g_ini);
    g_active = g_master != 0;
    ReadSettings();
    IniTime(g_iniTime);
}

// ------------------------------------------------------------ device objects
static void SafeRelease(IUnknown*& p)
{
    if (p) { p->Release(); p = NULL; }
}
#define RELEASE(p) SafeRelease((IUnknown*&)(p))

static void ReleaseFrameObjects()
{
    RELEASE(g_sceneSurf); RELEASE(g_sceneTex);
    RELEASE(g_stockSurf); RELEASE(g_stockTex);
    RELEASE(g_opaqueSurf); RELEASE(g_opaqueTex);
    RELEASE(g_depthSurf); RELEASE(g_depthTex);
    RELEASE(g_maskSurf); RELEASE(g_maskTex);
    RELEASE(g_state);
    RELEASE(g_gameRT); RELEASE(g_gameDS);
    g_w = g_h = 0;
    g_fmt = D3DFMT_UNKNOWN;
    g_snapped = false;
}

static void ReleaseAll()
{
    ReleaseFrameObjects();
    RELEASE(g_decl); RELEASE(g_vs); RELEASE(g_psCopy); RELEASE(g_psWater); RELEASE(g_psUnder); RELEASE(g_waveTex);
}

static HRESULT __stdcall ResetHook(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
{
    if (dev == g_dev)
        ReleaseFrameObjects();
    return g_realReset(dev, pp);
}

// Chained like postfx.cpp's: whatever sits in the slot now is called after us.
static bool HookReset(IDirect3DDevice9* dev)
{
    void** slot = &(*(void***)dev)[kVtReset];
    if (*slot == (void*)&ResetHook)
        return true;
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old))
        return false;
    g_realReset = (Reset_t)*slot;
    *slot = (void*)&ResetHook;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

static bool MakeTarget(IDirect3DDevice9* dev, UINT w, UINT h, D3DFORMAT fmt, DWORD usage, IDirect3DTexture9** tex,
                       IDirect3DSurface9** surf)
{
    if (FAILED(dev->CreateTexture(w, h, 1, usage, fmt, D3DPOOL_DEFAULT, tex, NULL)))
        return false;
    if (FAILED((*tex)->GetSurfaceLevel(0, surf))) {
        RELEASE(*tex);
        return false;
    }
    return true;
}

// The wave texture: a tiling height field (sines on whole-number wave vectors,
// so it wraps), stored as its slope (xy, 0.5 = flat) and a tiling foam noise
// (b), every mip level filled here. Many waves over a wide band of lengths and
// every direction, so one tile holds no few standout crests: a 128 tile of 14
// broad waves put the same handful of sun sparkles in every tile, a grid seen
// from above.
static bool MakeWaves(IDirect3DDevice9* dev)
{
    const int N = 256, levels = 9, NW = 36, NF = 12;
    if (FAILED(dev->CreateTexture(N, N, levels, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_waveTex, NULL)))
        return false;
    struct Wave { float kx, ky, amp, ph; };
    Wave w[NW], f[NF];
    unsigned seed = 12345u;
    auto rnd = [&seed]() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) * (1.0f / 16777216.0f); };
    for (int i = 0; i < NW; ++i) {
        float a = rnd() * 6.2831853f, km = 1.5f * powf(6.0f, rnd());     // 1.5 .. 9 waves per tile
        int kx = (int)floorf(km * cosf(a) + 0.5f), ky = (int)floorf(km * sinf(a) + 0.5f);
        if (!kx && !ky) kx = 2;
        float k = sqrtf((float)(kx * kx + ky * ky));
        Wave v = { (float)kx, (float)ky, 1.0f / (k * k + 0.5f), rnd() * 6.2831853f };
        w[i] = v;
    }
    for (int i = 0; i < NF; ++i) {
        int kx = (int)(rnd() * 17) - 8, ky = (int)(rnd() * 17) - 8;
        if (!kx && !ky) ky = 3;
        Wave v = { (float)kx, (float)ky, 1.0f, rnd() * 6.2831853f };
        f[i] = v;
    }
    float* sx = (float*)malloc(N * N * sizeof(float) * 3);
    if (!sx) { RELEASE(g_waveTex); return false; }
    float* sy = sx + N * N;
    float* fo = sy + N * N;
    float maxS = 1e-6f, sumS = 0, fLo = 1e9f, fHi = -1e9f;
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            float u = 6.2831853f * x / N, v = 6.2831853f * y / N;
            float ax = 0, ay = 0, fv = 0;
            for (int i = 0; i < NW; ++i) {
                float c = cosf(w[i].kx * u + w[i].ky * v + w[i].ph) * w[i].amp;
                ax += c * w[i].kx;                     // d/du of amp * sin(...)
                ay += c * w[i].ky;
            }
            for (int i = 0; i < NF; ++i)
                fv += sinf(f[i].kx * u + f[i].ky * v + f[i].ph);
            sx[y * N + x] = ax; sy[y * N + x] = ay; fo[y * N + x] = fv;
            maxS = fmaxf(maxS, fmaxf(fabsf(ax), fabsf(ay)));
            sumS += ax * ax + ay * ay;
            fLo = fminf(fLo, fv); fHi = fmaxf(fHi, fv);
        }
    // scale to about three times the typical slope (the rare peak clamps), so
    // more waves do not make the surface flatter
    maxS = fminf(maxS, 3.0f * sqrtf(sumS / (2.0f * N * N)));
    for (int lv = 0; lv < levels; ++lv) {
        int n = N >> lv, step = 1 << lv;
        D3DLOCKED_RECT lr;
        if (FAILED(g_waveTex->LockRect(lv, &lr, NULL, 0))) { free(sx); RELEASE(g_waveTex); return false; }
        for (int y = 0; y < n; ++y) {
            DWORD* row = (DWORD*)((BYTE*)lr.pBits + y * lr.Pitch);
            for (int x = 0; x < n; ++x) {
                float ax = 0, ay = 0, fv = 0;
                for (int j = 0; j < step; ++j)
                    for (int i = 0; i < step; ++i) {
                        int k = (y * step + j) * N + x * step + i;
                        ax += sx[k]; ay += sy[k]; fv += fo[k];
                    }
                float inv = 1.0f / (step * step);
                ax *= inv / maxS; ay *= inv / maxS; fv = (fv * inv - fLo) / (fHi - fLo);
                int r = (int)(127.5f + 127.0f * ax), g = (int)(127.5f + 127.0f * ay), b = (int)(255.0f * fv + 0.5f);
                r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
                row[x] = D3DCOLOR_ARGB(255, r, g, b);
            }
        }
        g_waveTex->UnlockRect(lv);
    }
    free(sx);
    return true;
}

static bool FormatOk(IDirect3DDevice9* dev, D3DFORMAT fmt, DWORD usage)
{
    IDirect3D9* d3d = NULL;
    D3DDEVICE_CREATION_PARAMETERS cp;
    D3DDISPLAYMODE mode;
    if (FAILED(dev->GetCreationParameters(&cp)) || FAILED(dev->GetDisplayMode(0, &mode)) ||
        FAILED(dev->GetDirect3D(&d3d)) || !d3d)
        return false;
    bool ok = SUCCEEDED(d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, mode.Format, usage,
                                               D3DRTYPE_TEXTURE, fmt));
    d3d->Release();
    return ok;
}

static bool EnsureObjects(IDirect3DDevice9* dev, const D3DSURFACE_DESC& d)
{
    if (dev != g_dev) {
        g_sceneTex = NULL; g_sceneSurf = NULL; g_stockTex = NULL; g_stockSurf = NULL;
        g_opaqueTex = NULL; g_opaqueSurf = NULL; g_depthTex = NULL; g_depthSurf = NULL;
        g_maskTex = NULL; g_maskSurf = NULL; g_state = NULL; g_decl = NULL; g_vs = NULL;
        g_psCopy = NULL; g_psWater = NULL; g_psUnder = NULL; g_waveTex = NULL; g_gameRT = NULL; g_gameDS = NULL;
        g_w = g_h = 0; g_fmt = D3DFMT_UNKNOWN;
        D3DDEVICE_CREATION_PARAMETERS cp;
        if (SUCCEEDED(dev->GetCreationParameters(&cp)) && (cp.BehaviorFlags & D3DCREATE_PUREDEVICE)) {
            Log("the device is PUREDEVICE (no state reads): water off");
            g_failed = true;
            return false;
        }
        if (!FormatOk(dev, D3DFMT_R32F, D3DUSAGE_RENDERTARGET) || !FormatOk(dev, kIntz, D3DUSAGE_DEPTHSTENCIL)) {
            Log("no R32F render targets or INTZ depth textures: water off");
            g_failed = true;
            return false;
        }
        if (!HookReset(dev)) {
            Log("could not hook Reset: water off");
            g_failed = true;
            return false;
        }
        D3DCAPS9 caps;
        g_sepAlpha = SUCCEEDED(dev->GetDeviceCaps(&caps)) &&
                     (caps.PrimitiveMiscCaps & D3DPMISCCAPS_SEPARATEALPHABLEND) != 0;
        g_dev = dev;
    }
    if (!g_decl) {
        static const D3DVERTEXELEMENT9 el[] = {
            { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
            D3DDECL_END()
        };
        if (FAILED(dev->CreateVertexDeclaration(el, &g_decl)) ||
            FAILED(dev->CreateVertexShader((const DWORD*)kWaterVS, &g_vs)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kWaterCopyDepthPS, &g_psCopy)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kWaterPS, &g_psWater)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kWaterUnderPS, &g_psUnder)) || !MakeWaves(dev)) {
            Log("creating the shaders or the wave texture failed (needs shader model 3): water off");
            ReleaseAll();
            g_failed = true;
            return false;
        }
    }
    D3DFORMAT fmt = (d.Format == D3DFMT_X8R8G8B8 || d.Format == D3DFMT_A8R8G8B8) ? d.Format : D3DFMT_A8R8G8B8;
    if (!g_sceneTex || g_w != d.Width || g_h != d.Height || g_fmt != fmt) {
        ReleaseFrameObjects();
        if (!MakeTarget(dev, d.Width, d.Height, fmt, D3DUSAGE_RENDERTARGET, &g_sceneTex, &g_sceneSurf) ||
            !MakeTarget(dev, d.Width, d.Height, fmt, D3DUSAGE_RENDERTARGET, &g_stockTex, &g_stockSurf) ||
            !MakeTarget(dev, d.Width, d.Height, D3DFMT_R32F, D3DUSAGE_RENDERTARGET, &g_opaqueTex, &g_opaqueSurf) ||
            !MakeTarget(dev, d.Width, d.Height, D3DFMT_A8R8G8B8, D3DUSAGE_RENDERTARGET, &g_maskTex, &g_maskSurf) ||
            !MakeTarget(dev, d.Width, d.Height, kIntz, D3DUSAGE_DEPTHSTENCIL, &g_depthTex, &g_depthSurf)) {
            Log("creating the %ux%u water targets failed: water off for now", d.Width, d.Height);
            ReleaseFrameObjects();
            return false;
        }
        g_w = d.Width; g_h = d.Height; g_fmt = fmt;
    }
    if (!g_state && FAILED(dev->CreateStateBlock(D3DSBT_ALL, &g_state))) {
        Log("CreateStateBlock failed: water off");
        g_failed = true;
        return false;
    }
    return true;
}

// ------------------------------------------------------------------ the frame
static bool Finite(const float* v, int n)
{
    for (int i = 0; i < n; ++i)
        if (!_finite(v[i])) return false;
    return true;
}

static bool IsPerspective(const float* p)
{
    return Finite(p, 16) && fabsf(p[11] - 1.0f) < 1e-3f && fabsf(p[15]) < 1e-3f && p[0] > 0 && p[5] > 0;
}

static void Colour(DWORD at, float out[3])
{
    out[0] = out[1] = out[2] = 0.5f;
    if (!Readable((const void*)at, 4)) return;
    DWORD c = *(const DWORD*)at;
    out[0] = ((c >> 16) & 255) / 255.0f; out[1] = ((c >> 8) & 255) / 255.0f; out[2] = (c & 255) / 255.0f;
}

// What the composite needs from the client, read as the liquid pass starts;
// a pointer so the offline test can stand in.
static bool ReadFrame(Frame& f)
{
    BYTE* gx = Readable((void*)kGxDevicePtr, 4) ? *(BYTE**)kGxDevicePtr : NULL;
    if (!gx || !Readable(gx + kGx_ViewBase, kGx_ViewStride * kGx_ViewDepth)) return false;
    DWORD index = *(DWORD*)(gx + kGx_ViewIndex);
    bool ok = false;
    if (index < kGx_ViewDepth) {
        memcpy(f.view, gx + kGx_ViewBase + index * kGx_ViewStride, 64);
        memcpy(f.proj, gx + kGx_Projection, 64);
        ok = Finite(f.view, 16) && IsPerspective(f.proj);
    }
    if (!ok) {
        memcpy(f.view, kViewGlobal, 64);
        memcpy(f.proj, kProjGlobal, 64);
        if (!Finite(f.view, 16) || !IsPerspective(f.proj)) return false;
    }
    // view -> world: the rigid inverse, plus the camera when the client draws
    // camera-relative (as lighting.cpp does)
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i)
            f.v2w[j * 4 + i] = f.view[i * 4 + j];
    f.v2w[3] = f.v2w[7] = f.v2w[11] = 0;
    for (int i = 0; i < 3; ++i)
        f.v2w[12 + i] = -(f.view[12] * f.view[i * 4 + 0] + f.view[13] * f.view[i * 4 + 1] +
                          f.view[14] * f.view[i * 4 + 2]);
    f.v2w[15] = 1;
    if (fabsf(f.view[12]) + fabsf(f.view[13]) + fabsf(f.view[14]) < 1.0f && Finite(kCameraPos, 3))
        for (int i = 0; i < 3; ++i) f.v2w[12 + i] += kCameraPos[i];

    f.farLimit = 1e5f;
    BYTE* wf = Readable((void*)kWorldFramePtr, 4) ? *(BYTE**)kWorldFramePtr : NULL;
    if (wf && Readable(wf + kWf_FarClip, 4)) {
        float fc = *(float*)(wf + kWf_FarClip);
        if (_finite(fc) && fc > 10.0f) f.farLimit = fc * 0.98f;
    }
    // the sun: against the client's shadow direction (lighting.cpp's reading)
    f.sunV[0] = 0; f.sunV[1] = 1; f.sunV[2] = 0; f.sunW = 0;
    BYTE* li = Readable((void*)kLightInfoPtr, 4) ? *(BYTE**)kLightInfoPtr : NULL;
    if (li && Readable(li + kLight_Dir, 12)) {
        const float* l = (const float*)(li + kLight_Dir);
        float len = sqrtf(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
        if (_finite(len) && len > 1e-4f) {
            float s[3] = { -l[0] / len, -l[1] / len, -l[2] / len };
            for (int j = 0; j < 3; ++j)
                f.sunV[j] = s[0] * f.view[0 * 4 + j] + s[1] * f.view[1 * 4 + j] + s[2] * f.view[2 * 4 + j];
            float up = s[2] * 4.0f;
            f.sunW = up < 0 ? 0 : up > 1 ? 1 : up;
        }
    }
    Colour(kDirectColorAt, f.sunCol);
    Colour(kAmbientColorAt, f.amb);
    Colour(kFogColorAt, f.murk);
    f.liquidOk = false;
    if (Readable((const void*)kLiquidColorsAt, 16)) {
        const DWORD* lc = (const DWORD*)kLiquidColorsAt;
        f.liquidOk = ((lc[0] | lc[1] | lc[2] | lc[3]) & 0xFFFFFF) != 0;
        for (int i = 0; i < 4; ++i) Colour(kLiquidColorsAt + i * 4, f.liquid[i]);
    }
    f.fogStart = f.fogEnd = 1e9f;
    if (Readable((const void*)kFogStartAt, 8)) {
        float fs = *(const float*)kFogStartAt, fe = *(const float*)kFogEndAt;
        if (_finite(fs) && _finite(fe) && fe > 1.0f && fe > fs) {
            f.fogStart = fs > 0.0f ? fs : 0.0f; f.fogEnd = fe;
        }
    }
    float range[2];
    memcpy(range, gx + kGx_DepthRange, sizeof(range));
    f.vp.MinZ = 0; f.vp.MaxZ = 1;
    if (Finite(range, 2) && range[0] >= 0.0f && range[1] <= 1.0f && range[1] - range[0] > 0.01f) {
        f.vp.MinZ = range[0]; f.vp.MaxZ = range[1];
    }
    return true;
}
static bool (*g_readFrame)(Frame&) = ReadFrame;
static DWORD (WINAPI* g_clock)() = GetTickCount;               // the offline test sets the time

// ------------------------------------------------------------------ wakes
// The visible units standing or swimming in water, within 60 yd of (cx, cy).
struct WakeScan { WakeUnit* out; int n, cap; float cx, cy; };
typedef int   (__cdecl* EnumCb_t)(DWORD lo, DWORD hi, void* arg);
typedef int   (__cdecl* EnumVisible_t)(EnumCb_t cb, void* arg);
typedef void* (__cdecl* ObjectPtr_t)(DWORD lo, DWORD hi, DWORD mask, const char* file, int line);

static int __cdecl WakeCb(DWORD lo, DWORD hi, void* arg)
{
    WakeScan& s = *(WakeScan*)arg;
    BYTE* u = (BYTE*)((ObjectPtr_t)kObjectPtr)(lo, hi, kTypeMaskUnit, __FILE__, __LINE__);
    if (!u || s.n >= s.cap) return 1;
    const float* p = (const float*)(u + kOff_Pos);
    float dx = p[0] - s.cx, dy = p[1] - s.cy;
    if (!(dx * dx + dy * dy < 60.0f * 60.0f)) return 1;
    const BYTE* q = *(const BYTE**)(u + kOff_Query);
    if (!q || !(*(const DWORD*)(q + kOff_QueryFlags) & 0x20)) return 1;
    float surf = *(const float*)(q + kOff_QuerySurface);
    if (!(p[2] < surf - 0.15f && p[2] > surf - 4.0f)) return 1;   // over it, or far below
    WakeUnit& w = s.out[s.n++];
    w.guid = ((unsigned __int64)hi << 32) | lo;
    w.x = p[0]; w.y = p[1]; w.z = p[2]; w.surface = surf;
    return 1;
}

static int CollectUnits(WakeUnit* out, int cap, const float* cam)
{
    if (!g_unitsOk) return 0;
    WakeScan s = { out, 0, cap, cam[0], cam[1] };
    __try {
        ((EnumVisible_t)kEnumVisible)(WakeCb, &s);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_unitsOk = false;
        Log("fault 0x%08lX walking units: wakes off for this session", GetExceptionCode());
    }
    return s.n;
}
static int (*g_collectUnits)(WakeUnit*, int, const float*) = CollectUnits;   // the offline test stands in

static void DropRipple(float x, float y, float z, float strength, DWORD now)
{
    Ripple& r = g_rip[g_ripNext];
    g_ripNext = (g_ripNext + 1) % kRipples;
    r.x = x; r.y = y; r.z = z; r.born = now; r.strength = strength;
}

// A unit that moved 0.8 yd since its last ripple drops one (stronger the faster
// it goes); a still one drops a faint one every 1.6 s.
static void UpdateWakes(const WakeUnit* units, int n, DWORD now)
{
    for (int i = 0; i < n; ++i) {
        const WakeUnit& u = units[i];
        WakeTrack* t = NULL, *oldest = &g_track[0];
        for (int k = 0; k < kTracks; ++k) {
            if (g_track[k].guid == u.guid) { t = &g_track[k]; break; }
            if ((int)(g_track[k].seen - oldest->seen) < 0) oldest = &g_track[k];
        }
        if (!t || now - t->seen > 1000) {                 // new (or back again)
            if (!t) t = oldest;
            t->guid = u.guid; t->x = u.x; t->y = u.y; t->dx = u.x; t->dy = u.y;
            t->seen = now; t->dropped = now;
            DropRipple(u.x, u.y, u.surface, 0.4f, now);
            continue;
        }
        float dt = (now - t->seen) / 1000.0f;
        float mx = u.x - t->x, my = u.y - t->y, moved = sqrtf(mx * mx + my * my);
        float since = sqrtf((u.x - t->dx) * (u.x - t->dx) + (u.y - t->dy) * (u.y - t->dy));
        float speed = dt > 0.0f ? moved / dt : 0.0f;
        bool drop = false;
        float strength = 0.25f;
        if (speed > 0.5f && speed < 40.0f && since >= 0.8f) {
            drop = true;
            strength = speed / 7.0f;
            strength = strength < 0.35f ? 0.35f : strength > 1.0f ? 1.0f : strength;
        } else if (now - t->dropped >= 1600) {
            drop = true;
        }
        if (drop) {
            DropRipple(u.x, u.y, u.surface, strength, now);
            t->dx = u.x; t->dy = u.y; t->dropped = now;
        }
        t->x = u.x; t->y = u.y; t->seen = now;
    }
}

// The live ripples as the shader takes them (relative to the camera). Returns how many.
static int RippleConstants(float (*c)[4], const float* cam, DWORD now)
{
    int n = 0;
    for (int i = 0; i < kRipples; ++i) {
        const Ripple& r = g_rip[i];
        DWORD age = now - r.born;
        if (r.strength <= 0.0f || age >= kRippleLifeMs) continue;
        c[n][0] = r.x - cam[0]; c[n][1] = r.y - cam[1]; c[n][2] = r.z - cam[2];
        c[n][3] = floorf(r.strength * 100.0f) * 4.0f + age / 1000.0f;
        ++n;
    }
    return n;
}

// The D3D shader the four liquid CGxShaders hold, once its offset is known.
static void ReadLiquidShaders()
{
    for (int i = 0; i < 4; ++i) {
        g_psNow[i] = NULL;
        if (g_psOff < 0 || !Readable((void*)kLiquidPs[i], 4)) continue;
        BYTE* obj = *(BYTE**)kLiquidPs[i];
        if (obj && Readable(obj + g_psOff, 4)) g_psNow[i] = *(void**)(obj + g_psOff);
    }
}
static void (*g_readLiquidShaders)() = ReadLiquidShaders;

// The class of the draw's pixel shader (-1: not a liquid). Until the offset is
// known, each liquid CGxShader's first 0x100 bytes are searched for it.
static int LiquidClass(IDirect3DPixelShader9* ps)
{
    if (!ps) return -1;
    for (int i = 0; i < 4; ++i)
        if (g_psNow[i] == ps) return kLiquidClass[i];
    if (g_psOff >= 0) return -1;
    for (int i = 0; i < 4; ++i) {
        if (!Readable((void*)kLiquidPs[i], 4)) continue;
        BYTE* obj = *(BYTE**)kLiquidPs[i];
        if (!obj || !Readable(obj, 0x100)) continue;
        for (int off = 0; off < 0x100; off += 4)
            if (*(void**)(obj + off) == (void*)ps) {
                g_psOff = off;
                Log("the liquid shaders' D3D pixel shader sits at CGxShader+0x%X (found through %s)", off,
                    kLiquidName[i]);
                g_readLiquidShaders();
                return kLiquidClass[i];
            }
    }
    if (++g_misses == 20000 && !g_saidMiss) {
        g_saidMiss = true;
        Log("20000 draws in the liquid pass, none with a liquid shader: is the liquid fixed-function?");
    }
    return -1;
}

// One triangle over the whole target, half a pixel up-left (xy = clip).
static void DrawFull(IDirect3DDevice9* dev, UINT w, UINT h)
{
    float ox = -1.0f / w, oy = 1.0f / h;
    const float tri[3][4] = {
        { -1 + ox,  1 + oy, 0, 1 },
        {  3 + ox,  1 + oy, 0, 1 },
        { -1 + ox, -3 + oy, 0, 1 },
    };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(tri[0]));
}

static void Sampler(IDirect3DDevice9* dev, DWORD s, IDirect3DBaseTexture9* tex, bool linear, bool wrap = false)
{
    dev->SetTexture(s, tex);
    D3DTEXTUREFILTERTYPE f = linear ? D3DTEXF_LINEAR : D3DTEXF_POINT;
    dev->SetSamplerState(s, D3DSAMP_MINFILTER, f);
    dev->SetSamplerState(s, D3DSAMP_MAGFILTER, f);
    dev->SetSamplerState(s, D3DSAMP_MIPFILTER, wrap ? D3DTEXF_LINEAR : D3DTEXF_NONE);
    D3DTEXTUREADDRESS a = wrap ? D3DTADDRESS_WRAP : D3DTADDRESS_CLAMP;
    dev->SetSamplerState(s, D3DSAMP_ADDRESSU, a);
    dev->SetSamplerState(s, D3DSAMP_ADDRESSV, a);
    dev->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->SetSamplerState(s, D3DSAMP_MAXMIPLEVEL, 0);
    dev->SetSamplerState(s, D3DSAMP_MIPMAPLODBIAS, 0);
}

// Our full-screen state over the game's (the state block holds the game's).
static void OwnState(IDirect3DDevice9* dev)
{
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetVertexDeclaration(g_decl);
    dev->SetVertexShader(g_vs);
}

// Put the game's state back, and set the shaders again through the device
// hooks so their trackers match the device (as postfx.cpp does).
static void GameState(IDirect3DDevice9* dev, IDirect3DSurface9* rt, IDirect3DSurface9* ds)
{
    for (DWORD s = 0; s < 6; ++s) dev->SetTexture(s, NULL);
    dev->SetRenderTarget(0, rt);
    dev->SetDepthStencilSurface(ds);
    g_state->Apply();
    IDirect3DVertexShader9* vs = NULL;
    if (SUCCEEDED(dev->GetVertexShader(&vs))) {
        dev->SetVertexShader(vs);
        if (vs) vs->Release();
    }
    IDirect3DPixelShader9* ps = NULL;
    if (SUCCEEDED(dev->GetPixelShader(&ps))) {
        dev->SetPixelShader(ps);
        if (ps) ps->Release();
    }
}

// Before the frame's first liquid draw: the scene, its depth (R32F and our
// INTZ), a white mask. False: this frame stays stock.
static bool Snapshot(IDirect3DDevice9* dev)
{
    IDirect3DSurface9* rt = NULL, *ds = NULL;
    IDirect3DTexture9* depthTex = NULL;
    D3DSURFACE_DESC rd = {}, dd = {};
    bool ok = SUCCEEDED(dev->GetRenderTarget(0, &rt)) && rt && SUCCEEDED(dev->GetDepthStencilSurface(&ds)) && ds;
    if (ok) { rt->GetDesc(&rd); ds->GetDesc(&dd); }
    if (ok && (dd.Format != kIntz || FAILED(ds->GetContainer(kIidTexture, (void**)&depthTex)) || !depthTex)) {
        if (!g_saidDepth)
            Log("the depth buffer is not readable (format 0x%08X, multisample %d): water stays stock. Needs "
                "Centurion graphics' INTZ depth (gxApi d3d9, no multisampling)", (unsigned)dd.Format,
                (int)dd.MultiSampleType);
        g_saidDepth = true;
        ok = false;
    }
    if (ok && (rd.Width != dd.Width || rd.Height != dd.Height || rd.MultiSampleType != D3DMULTISAMPLE_NONE)) {
        if (!g_saidTarget)
            Log("the liquid draws into a %ux%u target with a %ux%u depth buffer: water stays stock", rd.Width,
                rd.Height, dd.Width, dd.Height);
        g_saidTarget = true;
        ok = false;
    }
    D3DVIEWPORT9 vp;
    ok = ok && SUCCEEDED(dev->GetViewport(&vp)) && vp.Width && vp.Height && EnsureObjects(dev, rd) &&
         SUCCEEDED(dev->StretchRect(rt, NULL, g_sceneSurf, NULL, D3DTEXF_NONE));
    if (!ok) {
        if (depthTex) depthTex->Release();
        if (ds) ds->Release();
        if (rt) rt->Release();
        return false;
    }
    g_fr.vp.X = vp.X; g_fr.vp.Y = vp.Y; g_fr.vp.Width = vp.Width; g_fr.vp.Height = vp.Height;
    g_fr.vp.MinZ = vp.MinZ; g_fr.vp.MaxZ = vp.MaxZ;     // as the liquid draws with it
    float ext = vp.MaxZ - vp.MinZ;
    if (!(ext > 0.01f)) { g_fr.vp.MinZ = 0; ext = 1; }
    g_fr.depthA = g_fr.vp.MinZ + ext * (1.0f + g_fr.proj[10]) * 0.5f;
    g_fr.depthB = ext * g_fr.proj[14] * 0.5f;

    g_state->Capture();
    OwnState(dev);
    // the depth before the liquid: R32F + our INTZ (every pixel: z always)
    dev->SetRenderTarget(0, g_opaqueSurf);
    dev->SetDepthStencilSurface(g_depthSurf);
    D3DVIEWPORT9 full = { 0, 0, g_w, g_h, 0.0f, 1.0f };
    dev->SetViewport(&full);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);
    float c0[4] = { (float)g_w, (float)g_h, 1.0f / g_w, 1.0f / g_h };
    dev->SetPixelShaderConstantF(0, c0, 1);
    dev->SetPixelShader(g_psCopy);
    Sampler(dev, 0, depthTex, false);
    DrawFull(dev, g_w, g_h);
    // the mask: white (no liquid), alpha 0 (none of the client's water shows yet)
    dev->SetRenderTarget(0, g_maskSurf);
    dev->SetViewport(&full);
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0x00FFFFFF, 1.0f, 0);
    g_covUnknown = false;
    GameState(dev, rt, ds);

    RELEASE(g_gameRT); RELEASE(g_gameDS);
    g_gameRT = rt;                     // our references, released after the composite
    g_gameDS = ds;
    depthTex->Release();
    return true;
}

bool Water_Armed()
{
    return g_armed && !g_busy && !g_skipFrame;
}

bool Water_BeforeDraw(IDirect3DDevice9* dev)
{
    if (!g_armed || g_busy || g_skipFrame) return false;
    bool liquid = false;
    g_busy = true;
    __try {
        IDirect3DPixelShader9* ps = NULL;
        if (SUCCEEDED(dev->GetPixelShader(&ps)) && ps) {
            liquid = LiquidClass(ps) >= 0;
            ps->Release();
        }
        if (liquid && !g_snapped) {
            if (Snapshot(dev)) g_snapped = true;
            else { g_skipFrame = true; liquid = false; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true; g_armed = false; liquid = false;
        Log("fault 0x%08lX before a liquid draw: water off for this session", GetExceptionCode());
    }
    g_busy = false;
    return liquid;
}

// The draw once more into the mask (its class channel to 0) and our depth
// (written), with everything else the game set; then the game's targets and
// states back.
void Water_AfterDraw(IDirect3DDevice9* dev, bool indexed, D3DPRIMITIVETYPE prim, INT base, UINT minIndex,
                     UINT numVerts, UINT start, UINT count)
{
    if (!g_armed || g_busy || !g_snapped || g_skipFrame) return;
    g_busy = true;
    __try {
        IDirect3DPixelShader9* ps = NULL;
        int cls = -1;
        if (SUCCEEDED(dev->GetPixelShader(&ps)) && ps) { cls = LiquidClass(ps); ps->Release(); }
        IDirect3DSurface9* rt = NULL, *ds = NULL;
        if (cls >= 0 && SUCCEEDED(dev->GetRenderTarget(0, &rt)) && rt) {
            dev->GetDepthStencilSurface(&ds);
            if (rt != g_gameRT || ds != g_gameDS) {
                // drawn somewhere else (a reflection target?): leave it
                cls = -1;
            }
        }
        if (cls >= 0) {
            static const D3DRENDERSTATETYPE kRs[] = {
                D3DRS_COLORWRITEENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_BLENDOP,
                D3DRS_SEPARATEALPHABLENDENABLE, D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_STENCILENABLE,
                D3DRS_SRGBWRITEENABLE, D3DRS_SRCBLENDALPHA, D3DRS_DESTBLENDALPHA, D3DRS_BLENDOPALPHA,
            };
            const int n = sizeof(kRs) / sizeof(kRs[0]);
            DWORD saved[n];
            for (int i = 0; i < n; ++i) dev->GetRenderState(kRs[i], &saved[i]);
            D3DVIEWPORT9 vp;
            dev->GetViewport(&vp);
            // the mask's alpha gathers how much of the client's water shows (its
            // own blend alpha: low where it lets the beach show through), when
            // the client blends by that alpha; otherwise the shader is told
            bool byAlpha = g_sepAlpha && saved[1] && saved[3] == D3DBLEND_INVSRCALPHA &&
                           (saved[2] == D3DBLEND_SRCALPHA || saved[2] == D3DBLEND_ONE);
            if (!byAlpha) g_covUnknown = true;
            if (!g_saidBlend) {
                g_saidBlend = true;
                Log("client liquid blend: on %lu, src %lu, dest %lu: shore coverage from its alpha %s",
                    saved[1], saved[2], saved[3], byAlpha ? "yes" : "no (no fade by it)");
            }
            dev->SetRenderTarget(0, g_maskSurf);
            dev->SetDepthStencilSurface(g_depthSurf);
            dev->SetViewport(&vp);
            dev->SetRenderState(D3DRS_COLORWRITEENABLE, kClassChannel[cls] | (byAlpha ? D3DCOLORWRITEENABLE_ALPHA : 0));
            dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
            dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
            dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
            dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, byAlpha ? TRUE : FALSE);
            if (byAlpha) {                     // a = src + a (1 - src): coverage over coverage
                dev->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
                dev->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
                dev->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
            }
            dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
            dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
            dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
            dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
            if (indexed) dev->DrawIndexedPrimitive(prim, base, minIndex, numVerts, start, count);
            else         dev->DrawPrimitive(prim, start, count);
            dev->SetRenderTarget(0, rt);
            dev->SetDepthStencilSurface(ds);
            dev->SetViewport(&vp);
            for (int i = 0; i < n; ++i) dev->SetRenderState(kRs[i], saved[i]);
            ++g_liquidDraws[cls];
        }
        if (ds) ds->Release();
        if (rt) rt->Release();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true; g_armed = false;
        Log("fault 0x%08lX after a liquid draw: water off for this session", GetExceptionCode());
    }
    g_busy = false;
}

// After the liquid pass: the frame with the client's liquid, then our draw
// over every liquid pixel.
static void Composite(IDirect3DDevice9* dev)
{
    IDirect3DSurface9* rt = g_gameRT, *ds = g_gameDS;
    IDirect3DSurface9* cur = NULL;
    bool same = SUCCEEDED(dev->GetRenderTarget(0, &cur)) && cur == rt;
    if (cur) cur->Release();
    if (!same || FAILED(dev->StretchRect(rt, NULL, g_stockSurf, NULL, D3DTEXF_NONE)))
        return;
    const Frame& f = g_fr;
    float c[14][4] = {};
    c[0][0] = (float)g_w; c[0][1] = (float)g_h; c[0][2] = 1.0f / g_w; c[0][3] = 1.0f / g_h;
    c[1][0] = (float)f.vp.X; c[1][1] = (float)f.vp.Y; c[1][2] = (float)f.vp.Width; c[1][3] = (float)f.vp.Height;
    c[2][0] = f.proj[0]; c[2][1] = f.proj[5]; c[2][2] = f.proj[8]; c[2][3] = f.proj[9];
    c[3][0] = f.depthA; c[3][1] = f.depthB; c[3][2] = f.farLimit; c[3][3] = g_covUnknown ? 1.0f : 0.0f;
    for (int i = 0; i < 3; ++i) {                       // world.i = sum_j v[j] * v2w[j][i] + t[i]
        c[4 + i][0] = f.v2w[0 * 4 + i]; c[4 + i][1] = f.v2w[1 * 4 + i]; c[4 + i][2] = f.v2w[2 * 4 + i];
        c[4 + i][3] = f.v2w[12 + i];
        // world -> view rotation: view.i = sum_j w[j] * view[j][i]
        c[7 + i][0] = f.view[0 * 4 + i]; c[7 + i][1] = f.view[1 * 4 + i]; c[7 + i][2] = f.view[2 * 4 + i];
    }
    c[10][0] = f.sunV[0]; c[10][1] = f.sunV[1]; c[10][2] = f.sunV[2]; c[10][3] = f.sunW;
    c[11][0] = f.sunCol[0]; c[11][1] = f.sunCol[1]; c[11][2] = f.sunCol[2];
    c[11][3] = (float)(g_clock() % 3600000u) / 1000.0f;
    c[12][0] = g_reflections ? 1.0f : 0.0f; c[12][1] = g_waves;
    c[12][2] = f.farLimit * g_fadeStart; c[12][3] = f.farLimit * g_fadeEnd;
    c[13][0] = f.amb[0]; c[13][1] = f.amb[1]; c[13][2] = f.amb[2]; c[13][3] = (float)g_debug;

    g_state->Capture();
    OwnState(dev);
    dev->SetRenderTarget(0, rt);
    dev->SetDepthStencilSurface(NULL);
    D3DVIEWPORT9 full = { 0, 0, g_w, g_h, 0.0f, 1.0f };
    dev->SetViewport(&full);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                D3DCOLORWRITEENABLE_BLUE);
    dev->SetPixelShader(g_underMode ? g_psUnder : g_psWater);
    dev->SetPixelShaderConstantF(0, &c[0][0], 14);
    float u[2][4] = {};
    float rip[kRipples][4] = {};
    int ripples = g_wakes && !g_underMode ? RippleConstants(rip, &f.v2w[12], g_clock()) : 0;
    u[0][0] = f.murk[0]; u[0][1] = f.murk[1]; u[0][2] = f.murk[2]; u[0][3] = g_caustics;
    u[1][0] = (float)ripples; u[1][1] = g_underFog; u[1][2] = f.fogStart; u[1][3] = f.fogEnd;
    dev->SetPixelShaderConstantF(14, &u[0][0], 2);
    float liq[4][4] = {};
    for (int i = 0; i < 4; ++i) {
        liq[i][0] = f.liquid[i][0]; liq[i][1] = f.liquid[i][1]; liq[i][2] = f.liquid[i][2];
    }
    liq[0][3] = f.liquidOk ? 1.0f : 0.0f;
    dev->SetPixelShaderConstantF(16, &liq[0][0], 4);
    if (ripples) dev->SetPixelShaderConstantF(20, &rip[0][0], ripples);
    Sampler(dev, 0, g_sceneTex, true);
    Sampler(dev, 1, g_stockTex, false);
    Sampler(dev, 2, g_opaqueTex, false);
    Sampler(dev, 3, g_depthTex, false);
    Sampler(dev, 4, g_maskTex, false);
    Sampler(dev, 5, g_waveTex, true, true);
    DrawFull(dev, g_w, g_h);
    GameState(dev, rt, ds);
    if (!g_saidRun) {
        g_saidRun = true;
        Log("first water frame: %ux%u, viewport %lu,%lu %lux%lu z %.3f..%.3f, depth A %.6f B %.6f, far %.0f; "
            "liquid draws lake %d ocean %d magma %d", g_w, g_h, f.vp.X, f.vp.Y, f.vp.Width, f.vp.Height, f.vp.MinZ,
            f.vp.MaxZ, f.depthA, f.depthB, f.farLimit, g_liquidDraws[0], g_liquidDraws[1], g_liquidDraws[2]);
        Log("water colours %s: ocean %.2f %.2f %.2f -> %.2f %.2f %.2f, river %.2f %.2f %.2f -> %.2f %.2f %.2f; "
            "fog %.0f..%.0f yd", f.liquidOk ? "read" : "missing (the client's own colour used)",
            f.liquid[0][0], f.liquid[0][1], f.liquid[0][2], f.liquid[1][0], f.liquid[1][1], f.liquid[1][2],
            f.liquid[2][0], f.liquid[2][1], f.liquid[2][2], f.liquid[3][0], f.liquid[3][1], f.liquid[3][2],
            f.fogStart, f.fogEnd);
    }
    if (g_underMode && !g_saidUnder) {
        g_saidUnder = true;
        Log("first under-water frame: %ux%u, liquid draws %d / %d / %d, water colour %.2f %.2f %.2f", g_w, g_h,
            g_liquidDraws[0], g_liquidDraws[1], g_liquidDraws[2], f.murk[0], f.murk[1], f.murk[2]);
    }
}

// ------------------------------------------------------------------ the switch
static void Poll()
{
    GfxOptions_Poll();
    DWORD now = GetTickCount();
    if ((int)(now - g_nextPoll) >= 0) {
        g_nextPoll = now + 250;
        if (g_cvarOk) {
            BYTE* cv = (BYTE*)((CVarLookup_t)kCVarLookup)(kMasterCVar);
            const char* v = cv ? *(const char**)(cv + kCVarValue) : NULL;
            if (v && *v) {
                bool on = atoi(v) != 0;
                if (on != g_active) {
                    g_active = on;
                    Log("%s = %s: water %s, under water %s", kMasterCVar, v, on && g_enabled ? "on" : "off",
                        on && g_underOn ? "on" : "off");
                    if (!on) ReleaseFrameObjects();
                }
            }
        }
    }
    if ((int)(now - g_nextIni) >= 0) {
        g_nextIni = now + 1000;
        FILETIME t;
        if (IniTime(t) && CompareFileTime(&t, &g_iniTime) != 0) {
            g_iniTime = t;
            int was = g_enabled, wasUnder = g_underOn, wasWakes = g_wakes;
            ReadSettings();
            if (was != g_enabled || wasUnder != g_underOn || wasWakes != g_wakes || g_debug)
                Log("ini: Enabled %d, Reflections %d, Waves %.2f, Underwater %d, Wakes %d, Debug %d", g_enabled,
                    g_reflections, g_waves, g_underOn, g_wakes, g_debug);
            if (!g_enabled && !g_underOn) ReleaseFrameObjects();
        }
    }
}

static IDirect3DDevice9* GameDevice()
{
    BYTE* gx = *(BYTE**)kGxDevicePtr;
    return gx ? *(IDirect3DDevice9**)(gx + kGx_D3DDevice) : NULL;
}
static IDirect3DDevice9* (*g_getDevice)() = GameDevice;   // the offline test stands in

static void Arm(bool underWater)
{
    g_underMode = underWater;
    g_armed = false;
    g_snapped = false;
    g_skipFrame = false;
    if (g_failed) return;
    __try {
        Poll();
        if (!g_active || !(underWater ? g_underOn : g_enabled)) return;
        IDirect3DDevice9* dev = g_getDevice();
        if (!dev || dev->TestCooperativeLevel() != D3D_OK) return;
        if (!g_readFrame(g_fr)) return;
        g_readLiquidShaders();
        memset(g_liquidDraws, 0, sizeof(g_liquidDraws));
        ++g_frames;
        if (g_wakes && !underWater) {
            WakeUnit units[kTracks];
            float cam[3] = { g_fr.v2w[12], g_fr.v2w[13], g_fr.v2w[14] };
            UpdateWakes(units, g_collectUnits(units, kTracks, cam), g_clock());
        }
        g_armed = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
        Log("fault 0x%08lX arming the water pass: off for this session", GetExceptionCode());
    }
}

static void __cdecl Water_Pre()      { Arm(false); }
static void __cdecl Water_PreUnder() { Arm(true); }

static void __cdecl Water_Post()
{
    // under water with no surface drawn (looking down), the snapshot is made now
    bool run = g_armed && (g_snapped || g_underMode) && !g_skipFrame && !g_failed;
    g_armed = false;
    if (!run) { g_snapped = false; return; }
    g_busy = true;
    __try {
        IDirect3DDevice9* dev = g_getDevice();
        FrameCheck_Enter(dev, kFcWater);
        if (dev && !g_snapped) g_snapped = Snapshot(dev);
        if (dev && dev == g_dev && g_snapped) Composite(dev);
        FrameCheck_Leave(dev, kFcWater);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
        Log("fault 0x%08lX in the water composite: off for this session", GetExceptionCode());
    }
    g_busy = false;
    g_snapped = false;
    RELEASE(g_gameRT); RELEASE(g_gameDS);
}

// Replaces `call 0x77F020` at 0x4F9170: arm, the liquid pass, composite.
static __declspec(naked) void LiquidThunk()
{
    __asm {
        pushad
        pushfd
        call Water_Pre
        popfd
        popad
        call dword ptr [g_frameOrig]
        pushad
        pushfd
        call Water_Post
        popfd
        popad
        ret
    }
}

// Replaces `call 0x77F020` at 0x4F91B0 (the camera under water).
static __declspec(naked) void UnderThunk()
{
    __asm {
        pushad
        pushfd
        call Water_PreUnder
        popfd
        popad
        call dword ptr [g_frameOrig]
        pushad
        pushfd
        call Water_Post
        popfd
        popad
        ret
    }
}

void Water_Install()
{
    if (g_installed) return;
    g_installed = true;
    if (!g_hooks) {
        Log("[Water] Hooks = 0: the liquid pass is left stock");
        return;
    }
    if (!Sig(kLiquidPass, kLiquidPassSig, sizeof(kLiquidPassSig), "liquid pass 0x77F020"))
        return;
    if (!CallTargets(kSiteLiquid, kLiquidPass)) {
        Log("disabled: 0x%08X is not `call 0x%08X` (another mod patched it?)", kSiteLiquid, kLiquidPass);
        return;
    }
    g_cvarOk = Sig(kCVarLookup, kCVarLookupSig, sizeof(kCVarLookupSig), "CVar lookup");
    if (!WriteCall(kSiteLiquid, (void*)&LiquidThunk)) {
        Log("disabled: could not patch 0x%08X", kSiteLiquid);
        return;
    }
    WaterHooks hooks = { &Water_Armed, &Water_BeforeDraw, &Water_AfterDraw };
    Lighting_SetWaterHooks(hooks);
    if (!CallTargets(kSiteUnder, kLiquidPass) || !WriteCall(kSiteUnder, (void*)&UnderThunk))
        Log("the under-water liquid call 0x%08X was not patched: stock under water", kSiteUnder);
    g_unitsOk = Sig(kEnumVisible, kEnumSig, sizeof(kEnumSig), "EnumVisibleObjects") &&
                Sig(kObjectPtr, kObjectPtrSig, sizeof(kObjectPtrSig), "ObjectPtr");
    Log("installed at 0x%08X and 0x%08X (master %s now %s; Enabled %d, Reflections %d, Waves %.2f, Underwater %d, "
        "Wakes %d)", kSiteLiquid, kSiteUnder, kMasterCVar, g_active ? "on" : "off", g_enabled, g_reflections, g_waves,
        g_underOn, g_wakes);
}
