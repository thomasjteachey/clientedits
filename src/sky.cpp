// sky.cpp - the Forever-style sky for the 3.3.5a world: the "Realistic sky",
// "Clouds" and "Distance haze" controls on Video Options > Centurion Graphics >
// World. [Sky]; all follow the centurionGraphics master switch.
//
// WHAT IT DOES
//   Once a frame, after the solid world and lighting.cpp's pass, before the
//   height fog and sun shafts (atmosphere.cpp), the water and the particles: one
//   full-screen pass over the world viewport (sky_shaders.hlsl PS_Sky).
//   Sky pixels (nothing drawn: the stock dome, its flat cloud layer and any
//   skybox are all that is there) are painted over with
//     - the zone's own sky colours (the Light.dbc / LightIntBand bands the stock
//       dome uses, read live from the game's light block), laid out by elevation
//       the way the stock dome lays them out, the horizon in the game's exact fog
//       colour so distant terrain still meets the sky without a seam;
//     - a scattering glow around the sun in the zone's sun-halo colour, a
//       brighter horizon by day and a warm band toward a low sun;
//     - the sun and moon discs (the stock ones are under our paint);
//     - two cloud layers (soft cumulus lit from the sun's side with a silver
//       edge, thin high streaks) drifting with time, in place of the stock layer.
//   Under an M2 skybox (LightSkybox.dbc: [0xD38B5C] set) the skybox stays as it
//   is, only the glow is added; indoors the stock sky comes back (the player's
//   outdoors flag, as atmosphere.cpp uses it).
//   Geometry gets aerial perspective: the same sky colour along its ray, mixed
//   in by distance (HazeMax * (1 - exp(-d / HazeDistance))), so mountains fade
//   into the sky behind them, warmest toward the sun. The height fog that runs
//   next blends toward the game's fog colour, which is our horizon colour too,
//   so the two agree.
//
// WOW.EXE 3.3.5a 12340 ADDRESSES (read statically 2026-12-19, docs/SKY_RE.md)
//   0x007ECEF0  `mov eax, 0xD38B00; ret`: the world light block.
//     +0x018  0xD38B18  sky centre (world): the dome and its bodies sit on it.
//     +0x05C  0xD38B5C  the skybox model of the current light (0: none), set at
//                       0x7F3563 from LightSkybox.dbc via 0x7F30C0; +0x060 its
//                       weight (1.0 there); both zeroed on unload (0x7F1DB0).
//     +0x08C  0xD38B8C  the fog colour the world draws with; +0x094 fog end.
//     +0x0D4  0xD38BD4  the 18 LightIntBand colours (D3DCOLOR), memset by
//                       0x7F3583 (0x9C bytes with the float bands after them)
//                       and filled by 0x7ECD80 -> 0x7EBFF0: 0 ambient,
//                       1 direct (lighting.cpp's), 2 sky top, 3 middle,
//                       4 band 1, 5 band 2, 6 smog, 7 fog, 9 sun, 10 sun halo.
//     +0x328  0xD38E28  the sun body: sky centre + unit direction * radius
//                       (0x7EF161..0x7EF183 in the celestial update 0x7EECC0);
//     +0x348  0xD38E48  the moon body, built the same way (0x7EF339..).
//   0x004F9138  lighting.cpp's frame hook; we chain onto whatever the site
//               calls when we install (lighting's thunk), run it, then us.
//               atmosphere.cpp installs after us and chains onto our thunk.
//   [0xC5DF88]  CGxDevice (+0x397C device, +0xF80 depth range, +0xF88
//               projection, +0x1AF8 / +0x1B00 view stack): as lighting.cpp.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sky.h"
#include "sky_shaders.h"
#include "framecheck.h"

// ------------------------------------------------------------------ client ABI
static const DWORD kSiteFrame        = 0x004F9138;
static const DWORD kFrameStock       = 0x00780640;
static const DWORD kLightBlockFn     = 0x007ECEF0;
static const BYTE  kLightBlockSig[]  = { 0xB8, 0x00, 0x8B, 0xD3, 0x00, 0xC3 };
#define kSkyCenter   ((const float*)0x00D38B18)
#define kSkyboxModel (*(const DWORD*)0x00D38B5C)
#define kSkyboxBlend (*(const float*)0x00D38B60)
#define kFogColor    (*(const DWORD*)0x00D38B8C)
#define kFogEnd      (*(const float*)0x00D38B94)
#define kBands       ((const DWORD*)0x00D38BD4)
#define kSunBody     ((const float*)0x00D38E28)
#define kMoonBody    ((const float*)0x00D38E48)
#define kStarAlpha   (*(const BYTE*)0x00D38AEF)    // the stars object 0xD38AE4 +0xB: 0..255, drawn when >= 2
#define kLightInfo   (*(BYTE**)0x00CE04A8)     // +0x7C: the way the client's shadows fall
static const int kBandAmbient = 0, kBandDirect = 1, kBandTop = 2, kBandMiddle = 3, kBand1 = 4,
                 kBand2 = 5, kBandSmog = 6, kBandSun = 9, kBandHalo = 10, kBandCount = 18;

// Darker nights: the per-frame light update fills the 18 band colours, every
// path ending at 0x7F333B `call 0x7EE750`, which derives the world's draw
// colours from them (0xD38C70..0xD38CB8); the fog colour 0xD38B8C is band 8,
// read later in the same update (0x7F16F0). So the call is ours: scale the
// bands by the night, then the stock derive. 0xD38B04 = time of day, 0..1
// (x 2880 = half-minutes); 0xADFBC4 = the current map id.
static const DWORD kSiteLightDerive  = 0x007F333B;
static const DWORD kLightDerive      = 0x007EE750;
static const BYTE  kLightDeriveSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x28, 0x8B, 0x15, 0xD8, 0x8B, 0xD3, 0x00 };
#define kDayTime       (*(const float*)0x00D38B04)
#define kCurrentMapId  (*(const int*)0x00ADFBC4)
#define kBandsRW       ((DWORD*)0x00D38BD4)

static const DWORD kGetActiveGuid      = 0x004D3790;
static const BYTE  kGetActiveGuidSig[] = { 0x64, 0x8B, 0x0D, 0x2C, 0x00, 0x00, 0x00, 0xA1 };
static const DWORD kObjectPtr          = 0x004D4DB0;
static const BYTE  kObjectPtrSig[]     = { 0x55, 0x8B, 0xEC, 0x64, 0x8B, 0x0D, 0x2C };
static const DWORD kUnitOutdoors       = 0x0071B7F0;
static const BYTE  kUnitOutdoorsSig[]  = { 0x8B, 0x89, 0xB8, 0x00, 0x00, 0x00, 0x51, 0xE8 };
static const DWORD kTypeMaskPlayer     = 0x10;
typedef UINT64 (__cdecl*    GetActiveGuid_t)();
typedef void*  (__cdecl*    ObjectPtr_t)(DWORD lo, DWORD hi, DWORD mask, const char* file, int line);
typedef bool   (__fastcall* UnitOutdoors_t)(void* unit, void* unused);

static const DWORD kCVarLookup       = 0x00767460;
static const BYTE  kCVarLookupSig[]  = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x85, 0xC0 };
static const int   kCVarValue        = 0x28;
static const char  kCVarName[]       = "centurionGraphics";
typedef void* (__cdecl* CVarLookup_t)(const char* name);

#define kGxDevice      (*(BYTE**)0x00C5DF88)
static const DWORD kGx_D3DDevice   = 0x397C;
static const DWORD kGx_DepthRange  = 0xF80;
static const DWORD kGx_Projection  = 0xF88;
static const DWORD kGx_ViewIndex   = 0x1AF8;
static const DWORD kGx_ViewBase    = 0x1B00;
static const DWORD kGx_ViewStride  = 64;
static const DWORD kGx_ViewDepth   = 64;
#define kViewGlobal    ((const float*)0x00ADF5E8)
#define kProjGlobal    ((const float*)0x00ADF628)
#define kWorldFrame    (*(BYTE**)0x00B7436C)
static const DWORD kWf_FarClip     = 0xB14;
static const int   kVtReset        = 16;
static const D3DFORMAT kIntz       = (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z');
static const GUID kIidTexture = { 0x85c31227, 0x3de5, 0x4f00, { 0x9b, 0x3a, 0xf1, 0x1a, 0xc3, 0x8c, 0x18, 0xb5 } };
typedef HRESULT (__stdcall* Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

// ------------------------------------------------------------------ settings
static int   g_hooks      = 1;
static int   g_enabled    = 0;         // [Lighting] Enabled until the CVar is there
static int   g_sky        = 1;         // [Sky] Enabled (centurionSky)
static int   g_clouds     = 1;         // [Sky] Clouds (centurionSkyClouds)
static int   g_haze       = 1;         // [Sky] Haze (centurionSkyHaze)
static int   g_discs      = 1;         // [Sky] Discs: our sun and moon
static int   g_stars      = 1;         // [Sky] Stars: our star field (the game's are under our sky)
static float g_cover      = 0.45f;     // [Sky] CloudCover 0..1 (centurionSkyCloudCover)
static float g_hazeMax    = 0.5f;      // [Sky] HazeMax
static float g_hazeDist   = 1200.0f;   // [Sky] HazeDistance: yards for the haze to reach 63% of HazeMax
static float g_glow       = 1.0f;      // [Sky] Glow: the sun glow's gain
static float g_skyboxKeep = 1.0f;      // [Sky] SkyboxKeep: 1 = a skybox stays untouched
static int   g_darkNights = 1;         // [Sky] DarkNights (centurionDarkNights)
static float g_nightDark  = 0.5f;      // [Sky] NightDarkness 0..1 (centurionNightDarkness)
static int   g_nightMaps[16] = { 0, 1, 530, 571 };   // [Sky] NightMaps: open-world maps only
static int   g_nightMapN  = 4;
static char  g_dir[MAX_PATH];
static char  g_ini[MAX_PATH];
static FILETIME g_iniTime;

// ------------------------------------------------------------------ state
static bool  g_installed = false;
static bool  g_failed    = false;
static bool  g_active    = false;
static bool  g_cvarOk    = false;
static bool  g_outdoorOk = false;
static DWORD g_nextPoll  = 0, g_nextIni = 0;
static DWORD g_frameNext = 0;          // what 0x4F9138 called before us
static DWORD g_frame = 0;
static bool  g_saidNoDepth = false, g_saidRun = false;
static float g_outdoor = 1.0f;
static DWORD g_lastSkybox = 0xFFFFFFFF;
static double g_time = 0.0;
static DWORD g_lastTick = 0;
static bool  g_nightHooked = false;
static float g_nightOutdoor = 1.0f;    // eased player-outdoors for the night
static float g_nightNow = 0.0f;        // the night's share this frame, 0..1 (Sky_NightDarkness)
static float g_hazeC[19][4];           // the last drawn pass's constants (Sky_HazeConstants)
static bool  g_hazeFresh = false;      // drawn with haze since atmosphere.cpp last took them
static DWORD g_bandsSeen[kBandCount], g_bandsOrig[kBandCount];
static bool  g_bandsHave = false;
static int   g_lastNightLog = -1;

static IDirect3DDevice9*            g_dev   = NULL;
static IDirect3DVertexDeclaration9* g_decl  = NULL;
static IDirect3DVertexShader9*      g_vs    = NULL;
static IDirect3DPixelShader9*       g_ps    = NULL;
static IDirect3DStateBlock9*        g_state = NULL;
static Reset_t g_realReset = NULL;

static void Log(const char* fmt, ...)
{
    char path[MAX_PATH];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "%sAnimSpeedFix.log", g_dir);
    char msg[768];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf_s(msg, sizeof(msg) - 2, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strlen(msg);
    char line[900];
    int len = _snprintf_s(line, sizeof(line), _TRUNCATE, "[sky pid%lu] %s\r\n", GetCurrentProcessId(), msg);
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
    if (!VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    return (const BYTE*)p + n <= (const BYTE*)mbi.BaseAddress + mbi.RegionSize;
}

static bool Sig(DWORD at, const BYTE* sig, size_t n, const char* what)
{
    if (Readable((const void*)at, n) && memcmp((const void*)at, sig, n) == 0)
        return true;
    Log("disabled: %s at 0x%08X does not match (another client build?)", what, at);
    return false;
}

static DWORD CallTarget(DWORD site)
{
    if (!Readable((const void*)site, 5) || *(const BYTE*)site != 0xE8) return 0;
    return site + 5 + *(const LONG*)(site + 1);
}

static bool WriteCall(DWORD site, void* to)
{
    DWORD old;
    if (!VirtualProtect((void*)site, 5, PAGE_EXECUTE_READWRITE, &old))
        return false;
    *(BYTE*)site = 0xE8;
    *(LONG*)(site + 1) = (LONG)((DWORD)to - (site + 5));
    VirtualProtect((void*)site, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, 5);
    return true;
}

static bool InThisModule(DWORD p)
{
    HMODULE self = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)&InThisModule, &self) || !self)
        return false;
    HMODULE m = NULL;
    return GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              (LPCSTR)p, &m) && m == self;
}

static float IniFloat(const char* key, float def, float lo, float hi)
{
    char buf[32], d[32];
    _snprintf_s(d, sizeof(d), _TRUNCATE, "%g", def);
    GetPrivateProfileStringA("Sky", key, d, buf, sizeof(buf), g_ini);
    float v = (float)atof(buf);
    if (!(v >= lo)) v = lo;
    if (v > hi) v = hi;
    return v;
}

static bool IniTime(FILETIME& out)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(g_ini, GetFileExInfoStandard, &a)) return false;
    out = a.ftLastWriteTime;
    return true;
}

static void ReadSettings()
{
    g_sky        = GetPrivateProfileIntA("Sky", "Enabled", 0, g_ini) != 0;
    g_clouds     = GetPrivateProfileIntA("Sky", "Clouds", 1, g_ini) != 0;
    g_haze       = GetPrivateProfileIntA("Sky", "Haze", 1, g_ini) != 0;
    g_discs      = GetPrivateProfileIntA("Sky", "Discs", 1, g_ini) != 0;
    g_stars      = GetPrivateProfileIntA("Sky", "Stars", 1, g_ini) != 0;
    g_cover      = IniFloat("CloudCover", 0.2f, 0.0f, 1.0f);
    g_hazeMax    = IniFloat("HazeMax", 0.35f, 0.0f, 1.0f);
    g_hazeDist   = IniFloat("HazeDistance", 1200.0f, 50.0f, 20000.0f);
    g_glow       = IniFloat("Glow", 1.0f, 0.0f, 3.0f);
    g_skyboxKeep = IniFloat("SkyboxKeep", 1.0f, 0.0f, 1.0f);
    g_darkNights = GetPrivateProfileIntA("Sky", "DarkNights", 1, g_ini) != 0;
    g_nightDark  = IniFloat("NightDarkness", 0.5f, 0.0f, 1.0f);
    char maps[128];
    GetPrivateProfileStringA("Sky", "NightMaps", "0,1,530,571", maps, sizeof(maps), g_ini);
    g_nightMapN = 0;
    for (char* tok = maps; *tok && g_nightMapN < 16;) {
        while (*tok == ' ' || *tok == ',') ++tok;
        if (!*tok) break;
        g_nightMaps[g_nightMapN++] = atoi(tok);
        while (*tok && *tok != ',') ++tok;
    }
}

void Sky_LoadSettings(const char* dir)
{
    strcpy_s(g_dir, sizeof(g_dir), dir ? dir : "");
    _snprintf_s(g_ini, sizeof(g_ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);
    g_hooks   = GetPrivateProfileIntA("Sky", "Hooks", 1, g_ini);
    g_enabled = GetPrivateProfileIntA("Lighting", "Enabled", 1, g_ini);
    g_active  = g_enabled != 0;
    ReadSettings();
    IniTime(g_iniTime);
}

// ------------------------------------------------- device objects
static void SafeRelease(IUnknown*& p)
{
    if (p) { p->Release(); p = NULL; }
}
#define RELEASE(p) SafeRelease((IUnknown*&)(p))

static void ReleaseFrameObjects()
{
    RELEASE(g_state);
}

static HRESULT __stdcall ResetHook(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
{
    if (dev == g_dev)
        ReleaseFrameObjects();
    return g_realReset(dev, pp);
}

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

static bool EnsureObjects(IDirect3DDevice9* dev)
{
    if (dev != g_dev) {
        g_state = NULL; g_decl = NULL; g_vs = NULL; g_ps = NULL;   // their device is gone
        D3DDEVICE_CREATION_PARAMETERS cp;
        if (SUCCEEDED(dev->GetCreationParameters(&cp)) && (cp.BehaviorFlags & D3DCREATE_PUREDEVICE))
            return false;
        if (!HookReset(dev)) {
            Log("could not hook Reset: off");
            g_failed = true;
            return false;
        }
        g_dev = dev;
    }
    if (!g_decl) {
        static const D3DVERTEXELEMENT9 el[] = {
            { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
            D3DDECL_END()
        };
        if (FAILED(dev->CreateVertexDeclaration(el, &g_decl)) ||
            FAILED(dev->CreateVertexShader((const DWORD*)kSkyVS, &g_vs)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kSkyPS, &g_ps))) {
            Log("creating the shaders failed (needs shader model 3): off");
            RELEASE(g_decl); RELEASE(g_vs); RELEASE(g_ps);
            g_failed = true;
            return false;
        }
    }
    if (!g_state && FAILED(dev->CreateStateBlock(D3DSBT_ALL, &g_state)))
        return false;
    return true;
}

// ------------------------------------------------- the frame pass
// Everything the pass needs, gathered from the game (or a test) per frame.
struct SkyInputs {
    D3DVIEWPORT9 vp;                   // the world viewport
    float proj[16];                    // the client's GL-style projection (rows)
    float view[16];                    // the view matrix (rows: world axis -> view)
    float depthA, depthB, farLimit;
    float time;                        // seconds, for the cloud drift
    float sun[3], moon[3];             // toward the sun / moon, world, unit
    DWORD bands[kBandCount];           // LightIntBand colours (D3DCOLOR)
    DWORD fogColor;
    float fogEnd;
    float outdoor;                     // 0..1
    float skybox;                      // 0..1: how much a skybox owns the sky
    float stars;                       // 0..1: the game's star alpha
};

static float Clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static void Rgb(float* out, DWORD c, float w = 0.0f)
{
    out[0] = ((c >> 16) & 0xFF) / 255.0f;
    out[1] = ((c >> 8) & 0xFF) / 255.0f;
    out[2] = (c & 0xFF) / 255.0f;
    out[3] = w;
}

// The pixel constants c0..c18 for these inputs (see sky_shaders.hlsl).
static void BuildConstants(const SkyInputs& in, UINT texW, UINT texH, float c[19][4], float& replaceOut,
                           float& hazeOut)
{
    memset(c, 0, sizeof(float) * 19 * 4);
    c[0][0] = (float)in.vp.X; c[0][1] = (float)in.vp.Y; c[0][2] = (float)in.vp.Width; c[0][3] = (float)in.vp.Height;
    c[1][0] = 1.0f / texW; c[1][1] = 1.0f / texH; c[1][2] = in.time;
    c[2][0] = in.proj[0]; c[2][1] = in.proj[5]; c[2][2] = in.proj[8]; c[2][3] = in.proj[9];
    c[3][0] = in.depthA; c[3][1] = in.depthB; c[3][2] = in.farLimit;
    for (int r = 0; r < 3; ++r)
        for (int j = 0; j < 3; ++j)
            c[4 + r][j] = in.view[r * 4 + j];

    float sunZ = in.sun[2];
    float up = Clamp01((sunZ + 0.06f) * 8.0f);
    float night = 1.0f - Clamp01((sunZ + 0.10f) * 6.0f);
    float moonW = g_discs ? night * Clamp01(in.moon[2] * 10.0f) : 0.0f;
    // thick close fog (under water, zone fog walls): neither sky nor haze
    float under = Clamp01((in.fogEnd - 60.0f) / 80.0f);
    float replace = g_sky ? in.outdoor * under * (1.0f - in.skybox * g_skyboxKeep) : 0.0f;
    float haze = g_sky && g_haze ? g_hazeMax * in.outdoor * under : 0.0f;
    replaceOut = replace;
    hazeOut = haze;

    for (int j = 0; j < 3; ++j) { c[7][j] = in.sun[j]; c[8][j] = in.moon[j]; }
    c[7][3] = up;
    c[8][3] = moonW;
    Rgb(c[9], in.bands[kBandTop], replace);
    Rgb(c[10], in.bands[kBandMiddle], g_clouds ? g_cover : 0.0f);
    Rgb(c[11], in.bands[kBand1], haze);
    Rgb(c[12], in.bands[kBand2], 1.0f / g_hazeDist);
    Rgb(c[13], in.bands[kBandSmog], g_sky ? g_glow * in.outdoor * under : 0.0f);
    Rgb(c[14], in.fogColor, g_discs ? 1.0f : 0.0f);
    Rgb(c[15], in.bands[kBandSun], night);
    Rgb(c[16], in.bands[kBandHalo], g_stars ? Clamp01(in.stars) : 0.0f);
    Rgb(c[17], in.bands[kBandDirect]);
    Rgb(c[18], in.bands[kBandAmbient]);
}

static void SetPassStates(IDirect3DDevice9* dev)
{
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0x7);     // colour only: the frame's alpha stays the game's
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->SetVertexDeclaration(g_decl);
    dev->SetVertexShader(g_vs);
    dev->SetPixelShader(g_ps);
}

// The pass itself. The caller has checked the depth is INTZ. False: nothing to
// draw this frame or the pass objects could not be made.
static bool RenderSky(IDirect3DDevice9* dev, IDirect3DSurface9* depth, IDirect3DTexture9* depthTex,
                      const D3DSURFACE_DESC& dd, IDirect3DSurface9* rt, const SkyInputs& in)
{
    float c[19][4], replace = 0, haze = 0;
    BuildConstants(in, dd.Width, dd.Height, c, replace, haze);
    g_hazeFresh = false;
    if (haze > 0.001f) {               // handed to atmosphere.cpp for the transparent draws
        memcpy(g_hazeC, c, sizeof(g_hazeC));
        g_hazeFresh = true;
    }
    if (replace <= 0.001f && haze <= 0.001f && c[13][3] <= 0.001f)
        return false;
    if (!EnsureObjects(dev))
        return false;
    g_state->Capture();
    SetPassStates(dev);
    dev->SetDepthStencilSurface(NULL);           // never sample the bound depth buffer
    dev->SetRenderTarget(0, rt);
    dev->SetViewport(&in.vp);
    dev->SetPixelShaderConstantF(0, c[0], 19);
    dev->SetTexture(0, depthTex);
    static const float tri[3][4] = { { -1, -1, 0.5f, 1 }, { -1, 3, 0.5f, 1 }, { 3, -1, 0.5f, 1 } };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(tri[0]));
    dev->SetTexture(0, NULL);
    dev->SetRenderTarget(0, rt);       // (resets the viewport; the state block puts it back)
    dev->SetDepthStencilSurface(depth);
    g_state->Apply();
    // set the game's shaders again through the device hooks, so their trackers match
    IDirect3DVertexShader9* vs = NULL;
    if (SUCCEEDED(dev->GetVertexShader(&vs))) { dev->SetVertexShader(vs); if (vs) vs->Release(); }
    IDirect3DPixelShader9* ps = NULL;
    if (SUCCEEDED(dev->GetPixelShader(&ps))) { dev->SetPixelShader(ps); if (ps) ps->Release(); }
    return true;
}

static bool Finite(const float* v, int n)
{
    for (int i = 0; i < n; ++i)
        if (!_finite(v[i])) return false;
    return true;
}

static bool IsPerspective(const float* p)
{
    return Finite(p, 16) && fabsf(p[11] - 1.0f) < 1e-3f && fabsf(p[15]) < 1e-3f &&
           fabsf(p[0]) > 1e-4f && fabsf(p[5]) > 1e-4f;
}

static bool ReadMatrices(BYTE* gx, float* view, float* proj)
{
    DWORD index = *(DWORD*)(gx + kGx_ViewIndex);
    if (index < kGx_ViewDepth) {
        memcpy(view, gx + kGx_ViewBase + index * kGx_ViewStride, 64);
        memcpy(proj, gx + kGx_Projection, 64);
        if (Finite(view, 16) && IsPerspective(proj))
            return true;
    }
    memcpy(view, kViewGlobal, 64);
    memcpy(proj, kProjGlobal, 64);
    return Finite(view, 16) && IsPerspective(proj);
}

static bool PlayerOutdoors(bool& outdoors)
{
    outdoors = true;
    if (!g_outdoorOk) return false;
    __try {
        UINT64 guid = ((GetActiveGuid_t)kGetActiveGuid)();
        if (!guid) return false;
        void* unit = ((ObjectPtr_t)kObjectPtr)((DWORD)guid, (DWORD)(guid >> 32), kTypeMaskPlayer,
                                                __FILE__, __LINE__);
        if (!unit) return false;
        outdoors = ((UnitOutdoors_t)kUnitOutdoors)(unit, NULL);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Unit direction from the sky centre to a body; false if it is not placed.
static bool BodyDir(const float* body, float* out)
{
    float d[3] = { body[0] - kSkyCenter[0], body[1] - kSkyCenter[1], body[2] - kSkyCenter[2] };
    float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!_finite(len) || len < 1e-3f) return false;
    for (int i = 0; i < 3; ++i) out[i] = d[i] / len;
    return true;
}

// ------------------------------------------------------------------ darker nights
static float SmoothStep(float a, float b, float x)
{
    float t = Clamp01((x - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}

// How far into the night it is, 0..1: dusk from 20:00, darkest 23:00 to 03:00,
// light again by 06:00 (game time).
static float NightShare()
{
    float t = kDayTime;
    if (!_finite(t)) return 0.0f;
    t -= floorf(t);
    float h = t * 24.0f;
    return h >= 12.0f ? SmoothStep(20.0f, 23.0f, h) : 1.0f - SmoothStep(3.0f, 6.0f, h);
}

static bool NightMap()
{
    int map = kCurrentMapId;
    for (int i = 0; i < g_nightMapN; ++i)
        if (g_nightMaps[i] == map) return true;
    return false;
}

static DWORD ScaleColor(DWORD c, float k)
{
    DWORD out = c & 0xFF000000;
    for (int sh = 0; sh < 24; sh += 8) {
        float v = (float)((c >> sh) & 0xFF) * k + 0.5f;
        out |= (DWORD)(v > 255.0f ? 255.0f : v) << sh;
    }
    return out;
}

static void DarkenBands()
{
    DWORD* b = kBandsRW;
    // The update refills the bands every frame; if it ever did not, our own
    // last write is still there: start again from what the game gave.
    if (g_bandsHave && memcmp(b, g_bandsSeen, sizeof(g_bandsSeen)) == 0)
        memcpy(b, g_bandsOrig, sizeof(g_bandsOrig));
    else
        memcpy(g_bandsOrig, b, sizeof(g_bandsOrig));

    float night = 0.0f;
    if (g_active && g_darkNights && g_nightDark > 0.0f && NightMap())
        night = NightShare() * g_nightOutdoor;
    g_nightNow = night;
    float d = night * g_nightDark;
    if (d > 0.001f) {
        float world = 1.0f - 0.7f * d;   // ambient and direct light
        float air = 1.0f - 0.55f * d;    // sky, fog, clouds, water
        for (int i = 0; i < kBandCount; ++i) {
            if (i == kBandSun || i == kBandHalo) continue;   // the moon keeps its glow
            b[i] = ScaleColor(b[i], i <= kBandDirect ? world : air);
        }
    }
    memcpy(g_bandsSeen, b, sizeof(g_bandsSeen));
    g_bandsHave = true;

    int bucket = (int)(night * 10.0f + 0.5f);
    if (bucket != g_lastNightLog && (bucket == 0 || bucket == 10 || g_lastNightLog < 0)) {
        g_lastNightLog = bucket;
        Log("darker nights: map %d, time %.3f, night %.2f, darkness %.2f (ambient %08lX -> %08lX)", kCurrentMapId,
            kDayTime, night, g_nightDark, g_bandsOrig[0], b[0]);
    }
}

static void __cdecl LightDerive_Hook()
{
    if (!g_failed) {
        __try {
            DarkenBands();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            g_failed = true;
            Log("fault 0x%08lX darkening the night: the sky is stock for this session", GetExceptionCode());
        }
    }
    ((void (__cdecl*)())kLightDerive)();
}

bool Sky_HazeConstants(float out[19][4])
{
    if (!g_hazeFresh) return false;
    g_hazeFresh = false;
    memcpy(out, g_hazeC, sizeof(g_hazeC));
    return true;
}

float Sky_NightDarkness()
{
    return g_nightHooked ? g_nightNow : 0.0f;
}

static void Poll()
{
    DWORD now = GetTickCount();
    if ((int)(now - g_nextPoll) >= 0) {
        g_nextPoll = now + 250;
        if (g_cvarOk) {
            BYTE* cv = (BYTE*)((CVarLookup_t)kCVarLookup)(kCVarName);
            const char* v = cv ? *(const char**)(cv + kCVarValue) : NULL;
            if (v && *v) {
                bool on = atoi(v) != 0;
                if (on != g_active) {
                    g_active = on;
                    Log("%s = %s: sky %s", kCVarName, v, on ? "on" : "off");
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
            int sky = g_sky, clouds = g_clouds, haze = g_haze;
            ReadSettings();
            if (sky != g_sky || clouds != g_clouds || haze != g_haze)
                Log("ini changed: Enabled %d, Clouds %d, Haze %d (cover %.2f)", g_sky, g_clouds, g_haze, g_cover);
            if (!g_sky) ReleaseFrameObjects();
        }
    }
}

static void RunPass(IDirect3DDevice9* dev)
{
    BYTE* gx = kGxDevice;
    IDirect3DSurface9* depth = NULL;
    if (FAILED(dev->GetDepthStencilSurface(&depth)) || !depth)
        return;
    D3DSURFACE_DESC dd = {};
    IDirect3DTexture9* depthTex = NULL;
    depth->GetDesc(&dd);
    if (dd.Format != kIntz || FAILED(depth->GetContainer(kIidTexture, (void**)&depthTex))) {
        if (!g_saidNoDepth)
            Log("the bound depth buffer is not readable (format 0x%08X): the sky stays stock "
                "(needs [Lighting] Hooks = 1, gxApi d3d9, no multisampling)", (unsigned)dd.Format);
        g_saidNoDepth = true;
        depth->Release();
        return;
    }
    SkyInputs in = {};
    IDirect3DSurface9* rt = NULL;
    if (FAILED(dev->GetViewport(&in.vp)) || !in.vp.Width || !in.vp.Height || !ReadMatrices(gx, in.view, in.proj) ||
        FAILED(dev->GetRenderTarget(0, &rt)) || !rt) {
        depthTex->Release();
        depth->Release();
        return;
    }
    float range[2];
    memcpy(range, gx + kGx_DepthRange, sizeof(range));
    if (Finite(range, 2) && range[0] >= 0.0f && range[1] <= 1.0f && range[1] - range[0] > 0.01f) {
        in.vp.MinZ = range[0];
        in.vp.MaxZ = range[1];
    }
    float ext = in.vp.MaxZ - in.vp.MinZ;
    if (!(ext > 0.01f)) { in.vp.MinZ = 0.0f; ext = 1.0f; }
    in.depthA = in.vp.MinZ + ext * (1.0f + in.proj[10]) * 0.5f;
    in.depthB = ext * in.proj[14] * 0.5f;
    in.farLimit = 1e5f;
    BYTE* wf = kWorldFrame;
    if (wf && Readable(wf + kWf_FarClip, 4)) {
        float fc = *(float*)(wf + kWf_FarClip);
        if (_finite(fc) && fc > 10.0f) in.farLimit = fc * 0.98f;
    }

    // time for the cloud drift (wraps every 10 hours)
    DWORD now = GetTickCount();
    if (g_lastTick) {
        DWORD dt = now - g_lastTick;
        if (dt < 1000) g_time += dt * 0.001;
    }
    g_lastTick = now;
    if (g_time > 36000.0) g_time -= 36000.0;
    in.time = (float)g_time;

    // the sun: the visible body, else against the way the client's shadows fall
    if (!BodyDir(kSunBody, in.sun)) {
        in.sun[0] = 0; in.sun[1] = 0; in.sun[2] = 1;
        BYTE* li = kLightInfo;
        if (li && Readable(li + 0x7C, 12)) {
            const float* l = (const float*)(li + 0x7C);
            float len = sqrtf(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
            if (_finite(len) && len > 1e-4f)
                for (int i = 0; i < 3; ++i) in.sun[i] = -l[i] / len;
        }
    }
    if (!BodyDir(kMoonBody, in.moon)) {
        in.moon[0] = 0; in.moon[1] = 0; in.moon[2] = -1;
    }
    memcpy(in.bands, kBands, sizeof(in.bands));
    in.fogColor = kFogColor;
    in.fogEnd = _finite(kFogEnd) ? kFogEnd : 1000.0f;
    float sb = kSkyboxModel ? (_finite(kSkyboxBlend) ? Clamp01(kSkyboxBlend) : 1.0f) : 0.0f;
    in.skybox = sb;
    in.stars = kStarAlpha >= 2 ? kStarAlpha / 255.0f : 0.0f;
    bool outdoors = true;
    PlayerOutdoors(outdoors);
    g_outdoor += ((outdoors ? 1.0f : 0.0f) - g_outdoor) * 0.1f;
    in.outdoor = g_outdoor;

    bool skyboxNow = kSkyboxModel != 0;
    if ((DWORD)skyboxNow != g_lastSkybox || g_frame % 3600 == 0) {
        g_lastSkybox = skyboxNow;
        Log("frame %lu: skybox %s (weight %.2f), stars %.2f; sun %.2f %.2f %.2f, moon %.2f %.2f %.2f; fog %08X end %.0f; "
            "bands amb %08X dir %08X top %08X mid %08X b1 %08X b2 %08X smog %08X fog %08X sun %08X halo %08X",
            g_frame, skyboxNow ? "on" : "off", sb, in.stars, in.sun[0], in.sun[1], in.sun[2], in.moon[0], in.moon[1],
            in.moon[2], in.fogColor, in.fogEnd, in.bands[0], in.bands[1], in.bands[2], in.bands[3], in.bands[4],
            in.bands[5], in.bands[6], in.bands[7], in.bands[9], in.bands[10]);
    }

    if (RenderSky(dev, depth, depthTex, dd, rt, in) && !g_saidRun) {
        g_saidRun = true;
        Log("first frame: viewport %lux%lu, far %.0f, clouds %d (cover %.2f), haze %d (max %.2f, %.0f yd), "
            "discs %d, outdoors %.2f", in.vp.Width, in.vp.Height, in.farLimit, g_clouds, g_cover, g_haze, g_hazeMax,
            g_hazeDist, g_discs, in.outdoor);
    }
    rt->Release();
    depthTex->Release();
    depth->Release();
}

static void __cdecl Sky_Frame()
{
    ++g_frame;
    if (g_failed) return;
    __try {
        Poll();
        if (g_nightHooked && g_darkNights && g_nightDark > 0.0f) {
            bool outdoors = true;
            PlayerOutdoors(outdoors);
            g_nightOutdoor += ((outdoors ? 1.0f : 0.0f) - g_nightOutdoor) * 0.05f;
        }
        if (!g_active || !g_sky)
            return;
        BYTE* gx = kGxDevice;
        IDirect3DDevice9* dev = gx ? *(IDirect3DDevice9**)(gx + kGx_D3DDevice) : NULL;
        if (!dev || dev->TestCooperativeLevel() != D3D_OK)
            return;
        FrameCheck_Enter(dev, kFcSky);
        RunPass(dev);
        FrameCheck_Leave(dev, kFcSky);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
        Log("fault 0x%08lX in the pass: the sky is stock for this session", GetExceptionCode());
    }
}

// Replaces the call at 0x4F9138 (lighting's thunk, or `call 0x780640`): that
// first (it returns eax = &camera position, which the caller uses), then ours.
static __declspec(naked) void FrameThunk()
{
    __asm {
        call dword ptr [g_frameNext]
        pushad
        pushfd
        call Sky_Frame
        popfd
        popad
        ret
    }
}

// ------------------------------------------------------------------- install
void Sky_Install()
{
    if (g_installed) return;
    g_installed = true;
    if (!g_hooks) {
        Log("[Sky] Hooks = 0: the sky is left stock");
        return;
    }
    if (!Sig(kLightBlockFn, kLightBlockSig, sizeof(kLightBlockSig), "world light block 0x7ECEF0"))
        return;
    DWORD next = CallTarget(kSiteFrame);
    if (next != kFrameStock && !InThisModule(next)) {
        Log("disabled: 0x%08X calls 0x%08lX (another mod?)", kSiteFrame, next);
        return;
    }
    g_cvarOk = Sig(kCVarLookup, kCVarLookupSig, sizeof(kCVarLookupSig), "CVar lookup");
    g_outdoorOk = Sig(kGetActiveGuid, kGetActiveGuidSig, sizeof(kGetActiveGuidSig), "active player guid") &&
                  Sig(kObjectPtr, kObjectPtrSig, sizeof(kObjectPtrSig), "ObjectPtr") &&
                  Sig(kUnitOutdoors, kUnitOutdoorsSig, sizeof(kUnitOutdoorsSig), "unit outdoors");
    g_frameNext = next;
    if (!WriteCall(kSiteFrame, (void*)&FrameThunk)) {
        Log("disabled: could not patch 0x%08X", kSiteFrame);
        return;
    }
    Log("installed (follows %s, now %s; Enabled %d, Clouds %d, Haze %d; chained after 0x%08lX)",
        kCVarName, g_active ? "on" : "off", g_sky, g_clouds, g_haze, next);

    if (CallTarget(kSiteLightDerive) == kLightDerive && Sig(kLightDerive, kLightDeriveSig, sizeof(kLightDeriveSig),
                                                            "light derive 0x7EE750")) {
        g_nightHooked = WriteCall(kSiteLightDerive, (void*)&LightDerive_Hook);
        Log(g_nightHooked ? "darker nights: hooked 0x%08X (DarkNights %d, darkness %.2f, %d maps)"
                          : "darker nights: could not patch 0x%08X", kSiteLightDerive, g_darkNights, g_nightDark,
            g_nightMapN);
    } else {
        Log("darker nights: 0x%08X does not call 0x%08X (another mod?); nights stay stock", kSiteLightDerive,
            kLightDerive);
    }
}
