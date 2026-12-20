// lighting.cpp - screen-space ambient occlusion, a sun shadow map (in place of
// the client's own) and contact shadows for the 3.3.5a world (the modern-lighting
// work). [Lighting]; the Video > Effects "Centurion graphics" box, ON by default since 2026-12-20.
//
// WHAT IT DOES
//   Once a frame, after the solid world is drawn and before water, particles and
//   the UI:
//     0. the sun shadow map: casters culled from the sun's side by the
//        client's own shadow scene (models, units, buildings: on screen or
//        not) plus the frame's own terrain draws, recorded as the client made
//        them, replayed from the sun into a 2-cascade INTZ atlas (see "sun
//        shadow map" and "casters from the sun's side" below); the client's own
//        shadow maps are off meanwhile (extShadowQuality's setter at level 0,
//        the CVar untouched);
//     1. at Resolution x size: ambient occlusion (a hemisphere of samples around
//        each pixel) and a sun contact shadow (a march toward the sun through
//        the depth buffer: ContactLength yards for fine detail with the map,
//        ShadowLength without), into a small A8R8G8B8 target;
//     2. at full size: a depth-aware 4x4 filter of that target, the shadow-map
//        lookup (3x3-texel PCF), multiplied into the frame by the blend state.
//   A shadowed pixel keeps the zone's ambient light and loses its direct light:
//   the multiplier is ambient / (ambient + direct * N.L), from the client's own
//   day/night colours, so dusk and night shadows fade by themselves. Indoors the
//   sun term is off (the player's outdoors flag); the occlusion stays.
//   The switch is the centurionGraphics CVar, a checkbox on Video > Effects
//   (framexml/CenturionGraphics.lua): read every 250 ms, saved to the ini as
//   [Lighting] Enabled, effective at once. The hooks and the readable depth
//   buffer are set up for every client at start whether it is on or off, so the
//   box never needs a restart; [Lighting] Hooks = 0 leaves the renderer stock.
//   The other [Lighting] keys are re-read when the ini changes.
//
// HOW IT GETS A READABLE DEPTH BUFFER
//   Direct3D 9 cannot sample an ordinary depth surface, but it can sample an
//   INTZ depth texture (NVIDIA, AMD and Intel all support it). The client asks
//   for an automatic D24S8 depth buffer; we create the device without it, bind
//   an INTZ texture of the back buffer's size in its place, and do the same
//   after every Reset. The client never notices: GetDepthStencilSurface hands
//   it our surface. With Lumenveil installed, Lumenveil wraps the device and
//   does exactly this itself, so we leave the depth alone and read its texture.
//   At draw time the depth surface's container must be an INTZ texture, or the
//   pass stays off (logged once): multisampling, gxApi d3d9ex, no INTZ support.
//
// WOW.EXE 3.3.5a 12340 ADDRESSES (read statically 2026-12-19)
//   0x0068F4DE  CGxDeviceD3d: `mov eax,[ecx+0x40]; call eax` = IDirect3D9::
//               CreateDevice(this pushed at 0x68F4DD, adapter, type, hwnd,
//               flags 0x22 | 0x30 = HW vertex processing + PUREDEVICE, pp,
//               &[gx+0x397C]). Re-pointed to CreateDeviceHook (5-byte call).
//               The present parameters come from 0x68E250: +0x24 = auto depth
//               on, +0x28 its format. PUREDEVICE is dropped: a pure device
//               refuses the Get* calls and state blocks this pass needs.
//   0x004F9138  `call 0x780640` (returns &camera position 0xCD8F5C) in the world
//               orchestrator 0x4F8EA0, right after the opaque M2 pass (0x4F911D)
//               and the spell-target decal (0x4F9130), before the liquid
//               surfaces (0x4F9170). Re-pointed to FrameThunk: our passes, then
//               the original. Lumenveil patches 0x4FB03D, 0x4F911D, 0x4F9170
//               and 0x4F9281; goeditor's preview hook sits at 0x4F9122. None
//               overlap.
//   [0xC5DF88]  CGxDevice: +0x397C IDirect3DDevice9*, +0xF80 the pending world
//               depth range (MinZ, MaxZ), +0xF88 the GL-style projection
//               (row vectors, w = +view z, NDC z -1..1), +0x1AF8 view stack
//               index, +0x1B00 + 64 * index the current view matrix.
//               Fallbacks: view 0xADF5E8, projection 0xADF628. (The same reads
//               as Lumenveil's engine.cpp, which is where they were checked.)
//   [0xCE04A8]+0x7C  the direction the client's own shadows are cast along
//               (light travel, z < 0 by day): 0x7BB576 reads it for the
//               planar/model shadow setup.
//   0x00D38BD4 / 0x00D38BD8  the current ambient / direct light colour (BGRA).
//   [0xB7436C]+0xB14  the world frame's far clip.
//   0x004D3790 active player guid, 0x004D4DB0 ObjectPtr, 0x0071B7F0
//               CGUnit outdoors test, fastcall(unit, 0) -> bool.
//   0x0079AC21  `call 0x7BB570` (the client's shadow update) in the world update:
//               re-pointed to SunShadowsHook. 0x7BC1AA / 0x7BBC96 (its clears
//               inside the caster render 0x7BBC50) re-pointed to stubs. The
//               shadow scene's code and context: see "casters from the sun's
//               side" (read statically 2026-12-19).

// Since client-tweaks 1.00085 the shadow map is drawn as the game draws, not
// replayed at our pass: most of the client's geometry lives in dynamic buffers
// it rewrites within the frame, and a later replay read other vertices (whole
// frames went dark). The game's shadow scene draws into its cascade of the atlas
// with its own light projection (our depth-only state set, the game's own sets
// held and put back at the end), the camera's terrain draws go in as they are
// drawn, and our pass looks the map up in the game's light spaces. The replay is
// left for frames the scene did not run.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <intrin.h>
#include "lighting.h"
#include "lighting_shaders.h"
#include "atmosphere.h"
#include "gfxoptions.h"
#include "water.h"
#include "renderscale.h"
#include "framecheck.h"
#include "normalmaps.h"

// ------------------------------------------------------------------ client ABI
static const DWORD kSiteCreateDevice   = 0x0068F4DE;
static const DWORD kCreateDeviceCtxAt  = 0x0068F4DD;
static const BYTE  kCreateDeviceCtx[]  = { 0x50, 0x8B, 0x41, 0x40, 0xFF, 0xD0, 0x85, 0xC0 };

static const DWORD kSiteFrame          = 0x004F9138;
static const DWORD kFrameTarget        = 0x00780640;
static const BYTE  kFrameTargetSig[]   = { 0xB8, 0x5C, 0x8F, 0xCD, 0x00, 0xC3 };

static const DWORD kLightDirReadAt     = 0x007BB576;
static const BYTE  kLightDirReadSig[]  = { 0xA1, 0xA8, 0x04, 0xCE, 0x00, 0xD9, 0xEE, 0x8B, 0x48, 0x7C };

static const DWORD kGetActiveGuid      = 0x004D3790;
static const BYTE  kGetActiveGuidSig[] = { 0x64, 0x8B, 0x0D, 0x2C, 0x00, 0x00, 0x00, 0xA1 };
static const DWORD kObjectPtr          = 0x004D4DB0;
static const BYTE  kObjectPtrSig[]     = { 0x55, 0x8B, 0xEC, 0x64, 0x8B, 0x0D, 0x2C };
static const DWORD kCVarRegister       = 0x00767FC0;   // cdecl, 9 args (gamepad.cpp, nametag.cpp)
static const BYTE  kCVarRegisterSig[]  = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x53 };
static const DWORD kCVarLookup         = 0x00767460;   // cdecl(name) -> CVar* or 0
static const BYTE  kCVarLookupSig[]    = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x85, 0xC0 };
static const int   kCVarValue          = 0x28;         // char* current value
static const char  kCVarName[]         = "centurionGraphics";
// The client's shadow-map quality (extShadowQuality's setter; its CVar callback
// 0x78DCB0 calls it): cdecl(level) -> bool, stores [0xD43154] and marks the maps
// for a rebuild ([0xB1D51C]); level 0 draws no shadow maps at all (0x875FD6).
static const DWORD kSetShadowQuality   = 0x00874210;
static const BYTE  kSetShadowQualitySig[] = { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x75, 0x08, 0x56, 0xE8 };
#define kShadowQuality (*(int*)0x00D43154)
typedef int (__cdecl* SetShadowQuality_t)(int level);
#define kCameraPos     ((const float*)0x00CD8F5C)  // what 0x780640 returns
static const DWORD kUnitOutdoors       = 0x0071B7F0;
static const BYTE  kUnitOutdoorsSig[]  = { 0x8B, 0x89, 0xB8, 0x00, 0x00, 0x00, 0x51, 0xE8 };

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
#define kLightInfo     (*(BYTE**)0x00CE04A8)
static const DWORD kLight_Dir      = 0x7C;
#define kAmbientColor  (*(const DWORD*)0x00D38BD4)
#define kDirectColor   (*(const DWORD*)0x00D38BD8)
#define kWorldFrame    (*(BYTE**)0x00B7436C)
#define kSkyCenter     ((const float*)0x00D38B18)   // the visible sun (volumetric glow, log) is
#define kSunPosition   ((const float*)0x00D38E28)   // sun position - sky centre
static const DWORD kWf_FarClip     = 0xB14;
static const DWORD kTypeMaskPlayer = 0x10;

typedef UINT64 (__cdecl*    GetActiveGuid_t)();
typedef void*  (__cdecl*    ObjectPtr_t)(DWORD lo, DWORD hi, DWORD mask, const char* file, int line);
typedef bool   (__fastcall* UnitOutdoors_t)(void* unit, void* unused);
typedef void*  (__cdecl*    CVarRegister_t)(const char* name, int unknown, int flags, const char* def,
                                            void* callback, int category, int unk0, int userArg, int unk1);
typedef void*  (__cdecl*    CVarLookup_t)(const char* name);
typedef HRESULT (__stdcall* Reset_t)(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp);

static const D3DFORMAT kIntz = (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z');
// IID_IDirect3DTexture9 (d3d9.h), spelled out so no dxguid.lib is needed
static const GUID kIidTexture = { 0x85c31227, 0x3de5, 0x4f00, { 0x9b, 0x3a, 0xf1, 0x1a, 0xc3, 0x8c, 0x18, 0xb5 } };
static const int kVtCreateDevice = 16;   // IDirect3D9
static const int kVtReset        = 16;   // IDirect3DDevice9

// --------------------------------------------------------------- settings
static int   g_enabled       = 0;     // the effect (centurionGraphics); hooks go in regardless
static int   g_hooks         = 1;     // 0 = leave the renderer stock
static int   g_debug         = 0;     // 0 off, 1 AO only, 2 shadow only, 3 both (grey)
static int   g_logFrames     = 2;     // log this many frames' inputs after each (re)start
static float g_resolution    = 0.5f;
static float g_aoStrength    = 0.8f;
static float g_aoRadius      = 1.0f;
static int   g_aoSamples     = 12;
static float g_aoFadeStart   = 60.0f;
static float g_aoFadeEnd     = 150.0f;
static float g_shStrength    = 0.7f;
static float g_shLength      = 8.0f;
static float g_shThickness   = 1.5f;
static int   g_shSteps       = 16;
static float g_shFadeStart   = 80.0f;
static float g_shFadeEnd     = 200.0f;
static float g_normalBias    = 0.05f;
static float g_normalSmooth  = 0.3f;   // yards the sun/point-light normal is measured over (0 = per triangle)
static int   g_indoorShadows = 0;
static int   g_smEnabled     = 1;     // the sun shadow map (replaces the client's own)
static int   g_smSize        = 2048;  // texels per cascade side
static int   g_smCascades    = 2;
static float g_smSplit       = 40.0f;   // view depth where the far cascade takes over (yards)
static float g_smBlend       = 0.6f;    // the last part of the near cascade (of the split) mixed into the far one
static float g_smDistance    = 150.0f;  // no map shadow beyond this view depth (yards)
static int   g_smDynamic     = 0;       // 1 = replay draws that read dynamic buffers too
static float g_smReach       = 120.0f;  // casters this far towards the sun beyond a cascade (yards)
static int   g_terrSun       = 1;       // terrain casts from the sun's side, not only what the camera drew
static float g_terrReach     = 300.0f;  // ... from this far towards the sun (yards along the ground)
static float g_terrRise      = 400.0f;  // ... and no higher above the cascade than this (yards)
static float g_smBias        = 0.05f;   // yards along the light
static float g_smSlopeBias   = 3.0f;    // D3DRS_SLOPESCALEDEPTHBIAS while drawing casters (the filter reaches 2 texels)
static float g_smNormalOffset = 1.5f;   // texels along the surface normal before the lookup
static float g_contactLength = 1.0f;    // the screen-space march's reach with the map on (yards)
// The Video > Effects > Centurion Graphics switches (gfxoptions.cpp writes them
// to the ini): ambient occlusion, the sun shadow map, the short contact march.
// Sun shadows off gives the client its own shadows back.
static int   g_optAO         = 1;
static int   g_optSun        = 1;
static int   g_optContact    = 1;
// point lights (centurionPointLights): see "point lights" below
static int   g_plOn          = 1;
static float g_plStrength    = 1.0f;
static int   g_plMax         = 32;      // lights per screen tile, nearest first (8 per draw)
static float g_plRadius      = 40.0f;   // no light reaches further (yards)
static int   g_plDebug       = 0;       // 1 = the light gain as grey
static int   g_spOn          = 0;       // spell and fire light from glowing particles (off: authored lights only)
static float g_spStrength    = 1.0f;
// Sun shadow quality (centurionShadowQuality, ShadowQuality): 1 = Low, the two
// cascades with their fixed 3x3 filter, sized by the ShadowMapSize / ShadowSplit /
// ShadowDistance keys as before; 2 = High and 3 = Ultra set those themselves and
// add soft penumbrae (PCSS) and a far shadow map (see "the far map").
static int   g_smQuality     = 2;
static float g_farDistance   = 0.0f;    // far map reach, view depth (yards); 0 = no far map
static int   g_farSize       = 2048;
static int   g_farModels     = 0;       // the far map also takes the camera's model and building draws
static float g_softSun       = 0.045f;  // penumbra yards per yard between caster and receiver
static int   g_softTaps      = 0;       // 0 = the fixed 3x3 filter
static float g_softRadius    = 6.0f;    // the widest penumbra radius (texels)
// bounce light (centurionGI, [Lighting] GI): screen space, at the pass-1 size
static int   g_giOn          = 1;
static float g_giStrength    = 1.0f;
static float g_giRadius      = 5.0f;    // yards light is gathered from
static int   g_giSamples     = 16;
static float g_giClamp       = 0.6f;    // brightest sample: this x (ambient + direct light)
static int   g_giDebug       = 0;       // 1 = the gathered light alone
static int   g_giOffscreen   = 1;       // off-screen bounce from the sun shadow map (GIOffscreen)
static const float kRsmAlbedo = 0.35f;  // its stand-in albedo (the map holds depth only)
#define SM_ON (g_smEnabled && g_optSun)
static char  g_dir[MAX_PATH];
static char  g_ini[MAX_PATH];
static FILETIME g_iniTime;

// ------------------------------------------------------------------ state
static bool  g_installed = false;
static bool  g_failed    = false;     // a fault in the pass: off for the session
static bool  g_active    = false;     // centurionGraphics, polled
static bool  g_cvarOk    = false;
static DWORD g_nextCVarMs = 0;
static bool  g_ownDepth  = false;     // we replaced the automatic depth buffer
static bool  g_saidNoDepth = false;
static int   g_logLeft   = 0;
static DWORD g_frameNo   = 0;
static float g_drawView[16], g_drawCam[3];   // at the frame's last recorded world draw
static bool  g_drawSeen = false;
static float g_shadowCam[3];                 // when the game's shadow update ran
// the view and camera position the world was drawn with (the last draw before
// our pass); a pointer so the offline test, with no client, can leave it out
static void ReadDrawState();
static void (*g_readDrawState)() = ReadDrawState;
static float g_outdoor   = 1.0f;      // smoothed 0..1
static DWORD g_lastTick  = 0;

static IDirect3DDevice9*       g_dev       = NULL;
static IDirect3DTexture9*      g_depthTex  = NULL;   // our INTZ depth (g_ownDepth)
static IDirect3DSurface9*      g_depthSurf = NULL;
static IDirect3DTexture9*      g_lowTex    = NULL;
static IDirect3DSurface9*      g_lowSurf   = NULL;
static UINT                    g_lowW = 0, g_lowH = 0;
static IDirect3DStateBlock9*   g_state     = NULL;
static IDirect3DVertexDeclaration9* g_decl = NULL;
static IDirect3DVertexShader9* g_vs        = NULL;
static IDirect3DPixelShader9*  g_psOcc     = NULL;
static IDirect3DPixelShader9*  g_psCmp     = NULL;
static IDirect3DPixelShader9*  g_psCount   = NULL;
// Pixel counts from the GPU, read a few frames late (occlusion queries): what the
// pass darkens, so a frame where the whole scene dims shows up in the log.
// 0 = contact-march hits, 1 = dark ambient occlusion (both pass-1 texels),
// 2 = frame pixels the composite darkens by more than 1%.
enum { kCountKinds = 3, kCountRing = 4 };
static IDirect3DQuery9*        g_cq[kCountKinds][kCountRing];
static DWORD                   g_cqFrame[kCountRing];
static bool                    g_cqUsed[kCountRing];
static DWORD                   g_cqTotal[kCountRing][kCountKinds];
static int                     g_cqSlot = 0;
static bool                    g_cqOff = false;      // no occlusion queries on this device
static double                  g_cqPrev[kCountKinds];
static bool                    g_cqPrevOk = false;
static int                     g_cqFollow = 0;       // frames still logged after a jump
static double                  g_cqLast[kCountKinds];
// what each counted frame was built from, printed when its count jumps
struct FrameDiag {
    float view[16], drawView[16];          // the view at our pass, at the last world draw
    float camPass[3], camDraw[3], camShadow[3];
    float center[2][3], radius[2];
    float lsT[2][3];                        // the game's light space: its origin in the world
    int   rel[2], ok[2];
    unsigned lsDraws[2], capDraws, rDraws, dyn[2], dynSkipped;
    float depthA, depthB, sunV[3];
    int   light, drawSeen;
};
static FrameDiag g_fd[kCountRing], g_fdPrev;
static bool g_fdPrevOk = false;
static DWORD g_fdPrevFrame = 0;

static Reset_t                 g_realReset = NULL;
static DWORD                   g_frameOrig = kFrameTarget;

// the sun shadow map (see "sun shadow map" below)
static IDirect3DTexture9*      g_smTex     = NULL;   // INTZ atlas, cascades side by side
static IDirect3DSurface9*      g_smSurf    = NULL;
static IDirect3DSurface9*      g_smColor   = NULL;   // the colour target D3D9 insists on (NULL format if it can)
static UINT                    g_smW = 0, g_smH = 0;
static IDirect3DTexture9*      g_farTex    = NULL;   // the far map (INTZ, its own colour target)
static IDirect3DSurface9*      g_farSurf   = NULL;
static IDirect3DSurface9*      g_farColor  = NULL;
static UINT                    g_farW = 0;
static IDirect3DTexture9*      g_giSrcTex = NULL, *g_giTex = NULL;   // the frame's copy, the gathered light
static IDirect3DSurface9*      g_giSrcSurf = NULL, *g_giSurf = NULL;
static UINT                    g_giW = 0, g_giH = 0;
static D3DFORMAT               g_giFormat = D3DFMT_X8R8G8B8;           // the frame's
static bool                    g_giOff = false;                        // could not copy the frame
static IDirect3DPixelShader9*  g_psGI = NULL, *g_psGIC = NULL;
static IDirect3DPixelShader9*  g_psSmSolid = NULL;
static IDirect3DPixelShader9*  g_psSmAlpha = NULL;
static bool                    g_stockOk   = false;  // the client's shadow-quality setter checked
static int                     g_stockSaved = 0;     // the player's level while ours stands in
static void DropRecording();

// ------------------------------------------------------------------- logging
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
    int len = _snprintf_s(line, sizeof(line), _TRUNCATE,
                          "[lighting pid%lu] %s\r\n", GetCurrentProcessId(), msg);
    if (len < 0) return;

    HANDLE h = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w = 0;
    WriteFile(h, line, (DWORD)len, &w, NULL);
    CloseHandle(h);
}

static bool Readable(const void* p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof(mbi))) return false;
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

static bool InModule(const void* p, const char* module)
{
    HMODULE m = GetModuleHandleA(module);
    MEMORY_BASIC_INFORMATION mbi;
    return m && VirtualQuery(p, &mbi, sizeof(mbi)) && mbi.AllocationBase == (void*)m;
}

// ---------------------------------------------------------------- settings
static float IniFloat(const char* key, float def, float lo, float hi)
{
    char buf[64], defBuf[32];
    _snprintf_s(defBuf, sizeof(defBuf), _TRUNCATE, "%g", def);
    GetPrivateProfileStringA("Lighting", key, defBuf, buf, sizeof(buf), g_ini);
    float v = (float)atof(buf);
    return (v >= lo && v <= hi) ? v : def;
}

static int IniInt(const char* key, int def, int lo, int hi)
{
    int v = (int)GetPrivateProfileIntA("Lighting", key, def, g_ini);
    return (v >= lo && v <= hi) ? v : def;
}

static bool IniTime(FILETIME& out)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(g_ini, GetFileExInfoStandard, &a))
        return false;
    out = a.ftLastWriteTime;
    return true;
}

static void ReadSettings()
{
    g_debug         = IniInt  ("Debug",           0,     0, 4);
    g_logFrames     = IniInt  ("LogFrames",       2,     0, 100);
    g_resolution    = IniFloat("Resolution",      0.5f,  0.25f, 1.0f);
    g_aoStrength    = IniFloat("AoStrength",      0.8f,  0.0f, 1.0f);
    g_aoRadius      = IniFloat("AoRadius",        1.0f,  0.1f, 5.0f);
    g_aoSamples     = IniInt  ("AoSamples",       12,    4, 32);
    g_aoFadeStart   = IniFloat("AoFadeStart",     60.0f, 1.0f, 2000.0f);
    g_aoFadeEnd     = IniFloat("AoFadeEnd",       150.0f, 1.0f, 2000.0f);
    g_shStrength    = IniFloat("ShadowStrength",  0.7f,  0.0f, 1.0f);
    g_shLength      = IniFloat("ShadowLength",    8.0f,  0.5f, 60.0f);
    g_shThickness   = IniFloat("ShadowThickness", 1.5f,  0.1f, 20.0f);
    g_shSteps       = IniInt  ("ShadowSteps",     16,    4, 64);
    g_shFadeStart   = IniFloat("ShadowFadeStart", 80.0f, 1.0f, 2000.0f);
    g_shFadeEnd     = IniFloat("ShadowFadeEnd",   200.0f, 1.0f, 2000.0f);
    g_normalBias    = IniFloat("NormalBias",      0.05f, 0.0f, 1.0f);
    g_normalSmooth  = IniFloat("NormalSmooth",    0.3f,  0.0f, 2.0f);
    g_indoorShadows = IniInt  ("IndoorShadows",   0,     0, 1);
    g_smEnabled     = IniInt  ("ShadowMap",       1,     0, 1);
    g_smSize        = IniInt  ("ShadowMapSize",   2048,  512, 4096);
    g_smCascades    = IniInt  ("ShadowCascades",  2,     1, 2);
    g_smSplit       = IniFloat("ShadowSplit",     40.0f, 2.0f, 500.0f);
    g_smBlend       = IniFloat("ShadowBlend",     0.6f,  0.0f, 0.95f);
    g_smDistance    = IniFloat("ShadowDistance",  150.0f, 10.0f, 1000.0f);
    g_smReach       = IniFloat("ShadowReach",     120.0f, 0.0f, 1000.0f);
    g_terrSun       = IniInt  ("SunTerrain",      1,     0, 1);
    g_terrReach     = IniFloat("SunTerrainReach", 300.0f, 0.0f, 1500.0f);
    g_terrRise      = IniFloat("SunTerrainRise",  400.0f, 0.0f, 2000.0f);
    g_smBias        = IniFloat("ShadowBias",      0.05f, 0.0f, 2.0f);
    g_smSlopeBias   = IniFloat("ShadowSlopeBias", 3.0f,  0.0f, 16.0f);
    g_smNormalOffset = IniFloat("ShadowNormalOffset", 1.5f, 0.0f, 8.0f);
    g_smDynamic     = IniInt  ("ShadowDynamic",   0,     0, 1);
    g_contactLength = IniFloat("ContactLength",   1.0f,  0.0f, 60.0f);
    g_optAO         = IniInt  ("AmbientOcclusion", 1,    0, 1);
    g_optSun        = IniInt  ("SunShadows",      1,     0, 1);
    g_optContact    = IniInt  ("ContactShadows",  1,     0, 1);
    g_plOn          = IniInt  ("PointLights",     1,     0, 1);
    g_plStrength    = IniFloat("PointLightStrength", 0.9f, 0.0f, 2.0f);
    g_plMax         = IniInt  ("PointLightMax",   32,    0, 32);
    g_plRadius      = IniFloat("PointLightRadius", 40.0f, 1.0f, 100.0f);
    g_plDebug       = IniInt  ("PointLightDebug", 0,     0, 1);
    g_spOn          = IniInt  ("SpellLights",     0,     0, 1);
    g_spStrength    = IniFloat("SpellLightStrength", 1.0f, 0.0f, 3.0f);
    g_giOn          = IniInt  ("GI",              1,     0, 1);
    g_giStrength    = IniFloat("GIStrength",      1.0f,  0.0f, 4.0f);
    g_giRadius      = IniFloat("GIRadius",        5.0f,  0.5f, 30.0f);
    g_giSamples     = IniInt  ("GISamples",       16,    4, 32);
    g_giClamp       = IniFloat("GIClamp",         0.6f,  0.05f, 10.0f);
    g_giDebug       = IniInt  ("GIDebug",         0,     0, 1);
    g_giOffscreen   = IniInt  ("GIOffscreen",     1,     0, 1);
    g_smQuality     = IniInt  ("ShadowQuality",   3,     1, 3);
    g_softSun       = IniFloat("ShadowSoftness",  0.045f, 0.0f, 0.5f);
    g_farDistance   = 0.0f;
    g_farModels     = 0;
    g_softTaps      = 0;
    if (g_smQuality >= 2) {
        bool ultra = g_smQuality == 3;
        g_smSize      = ultra ? 3072 : 2048;
        g_smSplit     = ultra ? 35.0f : 30.0f;
        g_smDistance  = ultra ? 180.0f : 150.0f;
        g_farDistance = IniFloat("FarShadowDistance", ultra ? 900.0f : 500.0f, 0.0f, 2000.0f);
        g_farSize     = ultra ? 4096 : 2048;
        g_farModels   = IniInt  ("FarShadowModels", ultra ? 1 : 0, 0, 1);
        g_softTaps    = ultra ? 24 : 14;
        g_softRadius  = ultra ? 10.0f : 6.0f;
    } else if (g_smCascades > 1 && g_smSize * 2 > 8192)
        g_smSize = 2048;
    if (g_aoFadeEnd <= g_aoFadeStart) g_aoFadeEnd = g_aoFadeStart + 1.0f;
    if (g_shFadeEnd <= g_shFadeStart) g_shFadeEnd = g_shFadeStart + 1.0f;
    g_logLeft = g_logFrames;
}

void Lighting_LoadSettings(const char* dir)
{
    strcpy_s(g_dir, sizeof(g_dir), dir ? dir : "");
    _snprintf_s(g_ini, sizeof(g_ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);
    g_enabled = GetPrivateProfileIntA("Lighting", "Enabled", 1, g_ini);
    g_hooks   = GetPrivateProfileIntA("Lighting", "Hooks", 1, g_ini);
    g_active  = g_enabled != 0;
    ReadSettings();
    IniTime(g_iniTime);
}

// ------------------------------------------------------------ device objects
static void SafeRelease(IUnknown*& p)
{
    if (p) { p->Release(); p = NULL; }
}
#define RELEASE(p) SafeRelease((IUnknown*&)(p))

// The pool-DEFAULT objects and the state block: gone before every Reset.
static void OwnEnd();
static void FrameCheck_Release();
static void ReleaseFrameObjects()
{
    OwnEnd();                         // never across a Reset holding the game's target
    FrameCheck_Release();
    DropRecording();                  // it holds the game's buffers: a Reset fails while they live
    RELEASE(g_lowSurf);
    RELEASE(g_lowTex);
    RELEASE(g_state);
    RELEASE(g_smSurf);
    RELEASE(g_smTex);
    RELEASE(g_smColor);
    RELEASE(g_farSurf);
    RELEASE(g_farTex);
    RELEASE(g_farColor);
    g_farW = 0;
    RELEASE(g_giSrcSurf);
    RELEASE(g_giSrcTex);
    RELEASE(g_giSurf);
    RELEASE(g_giTex);
    g_giW = g_giH = 0;
    g_giOff = false;
    for (int k = 0; k < kCountKinds; ++k)
        for (int i = 0; i < kCountRing; ++i)
            RELEASE(g_cq[k][i]);
    memset(g_cqUsed, 0, sizeof(g_cqUsed));
    g_cqPrevOk = false;
    g_lowW = g_lowH = 0;
    g_smW = g_smH = 0;
}

static void ReleaseOwnDepth()
{
    RELEASE(g_depthSurf);
    RELEASE(g_depthTex);
}

// INTZ in place of the automatic depth buffer; on failure an ordinary depth
// surface, so the client still has one (and the pass stays off).
static bool BindOwnDepth(IDirect3DDevice9* dev, D3DFORMAT fallback)
{
    ReleaseOwnDepth();
    IDirect3DSurface9* bb = NULL;
    D3DSURFACE_DESC desc = {};
    if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) {
        bb->GetDesc(&desc);
        bb->Release();
    }
    if (desc.Width &&
        SUCCEEDED(dev->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_DEPTHSTENCIL, kIntz,
                                     D3DPOOL_DEFAULT, &g_depthTex, NULL)) &&
        SUCCEEDED(g_depthTex->GetSurfaceLevel(0, &g_depthSurf)) &&
        SUCCEEDED(dev->SetDepthStencilSurface(g_depthSurf))) {
        Log("INTZ depth %ux%u bound in place of the automatic depth buffer", desc.Width, desc.Height);
        return true;
    }
    ReleaseOwnDepth();
    IDirect3DSurface9* plain = NULL;
    if (desc.Width &&
        SUCCEEDED(dev->CreateDepthStencilSurface(desc.Width, desc.Height,
                                                 fallback != D3DFMT_UNKNOWN ? fallback : D3DFMT_D24S8,
                                                 D3DMULTISAMPLE_NONE, 0, FALSE, &plain, NULL))) {
        dev->SetDepthStencilSurface(plain);
        plain->Release();
    }
    Log("INTZ depth could not be created (%ux%u); an ordinary depth buffer is bound, lighting off",
        desc.Width, desc.Height);
    return false;
}

// ============================================================ sun shadow map
// The client's world shaders take an object to VIEW space first and then
// multiply by a projection kept in fixed constants (Shaders\Vertex\vs_3_0, read
// 2026-12-19): models and buildings (Diffuse_*, Color_*, MapObj*) hold it
// transposed in c2..c5 (`dp4 o0.x, c2, r0` ...), terrain and ground clutter
// (Terrain, DetailDoodad) as rows in c4..c7 (`mad o0, r0.w, c7, r1`). Water,
// UI use other layouts and are left out; the client's shadow shader
// (ShadowMap.bls, bones and all) is laid out like the models.
// So the frame's own opaque draws, recorded as the game makes them, draw again
// from the sun when that projection is swapped for view -> light clip: every
// caster the camera sees, in its real shape, bones and all.
//
// Recording runs from Present to our pass (0x4F9138: after the opaque models,
// before water): every SetVertexShaderConstantF/I/B goes into a log, and every
// draw that writes depth into our INTZ buffer with a classified shader and no
// blending adds a record holding (AddRef'd) its shader, declaration, streams,
// indices and, when alpha-tested, texture 0. The replay walks the log once per
// cascade into one INTZ atlas. The camera's draws miss casters it does not see
// (culled by the client), so models and buildings come from the client's own
// shadow scene instead when it runs ("casters from the sun's side"); terrain
// stays the camera's.

struct FrameInputs {
    D3DVIEWPORT9 vp;            // the world viewport, MinZ/MaxZ = the world depth range
    float proj[16];             // the client's GL-style projection (row vectors, w = +view z)
    float viewToWorld[16];      // row vectors: view -> a world-fixed frame (for texel snapping)
    float depthA, depthB, farLimit;
    float sunW[3];              // toward the sun, world
    float sunV[3];              // toward the sun, view
    float shadowW, ambL, dirL;
    float dirRgb[3];            // the direct (sun) light's colour, 0..1 (0, 0, 0: grey at dirL)
    float ambRgb[3];            // the ambient light's colour, 0..1 (the shade's hue, PS_Composite)
    bool  body;                 // the visible sun's direction is known (bodyV, bodyUp)
    float bodyV[3];             // toward the visible sun disc, view (not the shadow light)
    float bodyUp;               // its height: world z of that direction (below 0 = set)
};

enum { kVtPresent = 17, kVtSetRenderTarget = 37, kVtGetRenderTarget = 38, kVtSetDepthStencil = 39,
       kVtGetDepthStencil = 40, kVtSetViewport = 47,
       kVtSetRenderState = 57, kVtDrawPrimitive = 81, kVtDrawIndexed = 82, kVtCreateVS = 91, kVtSetVS = 92,
       kVtSetVSConstF = 94, kVtSetVSConstI = 96, kVtSetVSConstB = 98, kVtSetPixelShader = 107 };
enum { kLayoutNone = 0, kLayoutT = 1, kLayoutR = 2 };   // projection: transposed at c2 / rows at c4
static const UINT kLayoutBase[3] = { 0, 2, 4 };

typedef HRESULT (__stdcall* Present_t)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
typedef HRESULT (__stdcall* SetDS_t)(IDirect3DDevice9*, IDirect3DSurface9*);
typedef HRESULT (__stdcall* GetDS_t)(IDirect3DDevice9*, IDirect3DSurface9**);
typedef HRESULT (__stdcall* GetRT_t)(IDirect3DDevice9*, DWORD, IDirect3DSurface9**);
typedef HRESULT (__stdcall* DrawPrim_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
typedef HRESULT (__stdcall* DrawIdx_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
typedef HRESULT (__stdcall* CreateVS_t)(IDirect3DDevice9*, const DWORD*, IDirect3DVertexShader9**);
typedef HRESULT (__stdcall* SetVS_t)(IDirect3DDevice9*, IDirect3DVertexShader9*);
typedef HRESULT (__stdcall* SetConstF_t)(IDirect3DDevice9*, UINT, const float*, UINT);
typedef HRESULT (__stdcall* SetConstI_t)(IDirect3DDevice9*, UINT, const int*, UINT);
typedef HRESULT (__stdcall* SetConstB_t)(IDirect3DDevice9*, UINT, const BOOL*, UINT);
typedef HRESULT (__stdcall* SetRT_t)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
typedef HRESULT (__stdcall* SetVP_t)(IDirect3DDevice9*, const D3DVIEWPORT9*);
typedef HRESULT (__stdcall* SetRS_t)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD);
typedef HRESULT (__stdcall* SetPS_t)(IDirect3DDevice9*, IDirect3DPixelShader9*);

static Present_t   g_realPresent   = NULL;
static SetDS_t     g_realSetDS     = NULL;
static GetDS_t     g_realGetDS     = NULL;
static GetRT_t     g_realGetRT     = NULL;
static DrawPrim_t  g_realDrawPrim  = NULL;
static DrawIdx_t   g_realDrawIdx   = NULL;
static CreateVS_t  g_realCreateVS  = NULL;
static SetVS_t     g_realSetVS     = NULL;
static SetConstF_t g_realSetConstF = NULL;
static SetConstI_t g_realSetConstI = NULL;
static SetConstB_t g_realSetConstB = NULL;
static SetRT_t     g_realSetRT     = NULL;
static SetVP_t     g_realSetVP     = NULL;
static SetRS_t     g_realSetRS     = NULL;
static SetPS_t     g_realSetPS     = NULL;

// Drawing into the shadow map at the moment the game draws: its buffers hold
// the right vertices then (most of them are dynamic and rewritten within the
// frame, so a later replay can read other vertices). "Own" state: our target,
// depth, viewport, pixel shader and depth-only render states are set; the game's
// values are kept to be put back. While the game's shadow scene runs (its draws
// never reach the screen) its own sets of these are held, not applied, and the
// last ones are put back at the end, so its state cache stays true.
static const D3DRENDERSTATETYPE kOwnRS[] = {
    D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ZFUNC, D3DRS_ALPHATESTENABLE, D3DRS_ALPHABLENDENABLE,
    D3DRS_COLORWRITEENABLE, D3DRS_CULLMODE, D3DRS_FILLMODE, D3DRS_STENCILENABLE, D3DRS_SCISSORTESTENABLE,
    D3DRS_CLIPPLANEENABLE, D3DRS_DEPTHBIAS, D3DRS_SLOPESCALEDEPTHBIAS };
enum { kOwnRSCount = sizeof(kOwnRS) / sizeof(kOwnRS[0]) };
struct GameState {
    IDirect3DSurface9* rt;
    IDirect3DSurface9* ds;
    D3DVIEWPORT9 vp;
    IDirect3DPixelShader9* ps;
    DWORD rs[kOwnRSCount];
};
static GameState g_game = {};
static bool g_ownOn = false;           // our state is set (g_game holds the game's)
static bool g_saidAtlasAsDepth = false;
static void* g_saidWorldDepth = (void*)1;   // the last other depth the world drew with (logged on change)
static bool g_saidLsDevice = false;
static bool g_ownHold = false;         // and the game's own sets are held (its shadow scene)
static IDirect3DDevice9* g_ownDev = NULL;
static IDirect3DPixelShader9* g_ownPs = NULL;
static IDirect3DDevice9* g_capDev = NULL;   // the device the recording runs on
static int OwnRSIndex(D3DRENDERSTATETYPE st)
{
    for (int i = 0; i < kOwnRSCount; ++i)
        if (kOwnRS[i] == st) return i;
    return -1;
}

static bool  g_smHooked   = false;
static bool  g_capturing  = false;    // between Present and our pass
static bool  g_inPass     = false;    // our own device calls: never recorded
static IDirect3DVertexShader9* g_curVs = NULL;
static BYTE  g_curLayout  = kLayoutNone;
static IDirect3DSurface9* g_curDepth = NULL;
static void* g_curDepthFrom = NULL;   // return address of the call that bound g_curDepth
// The INTZ surface the last Reset released (an address only, never touched).
// gx keeps a raw, unreferenced copy of the bound depth at [0xC6033C] (saved by
// 0x68E510, bound again by 0x68E540): the stock automatic depth surface keeps
// its address across a Reset, ours is a new texture, so the saved copy would
// point at freed memory and the world would draw with a dead depth buffer (the
// see-through world with sun shadows on, after changing a Video setting).
static IDirect3DSurface9* g_deadDepth = NULL;
static bool g_saidDeadDepth = false;
static IDirect3DSurface9** const kGxSavedDepth = (IDirect3DSurface9**)0x00C6033C;
static void* const kGxRestoreDepthRet = (void*)0x0068E561;   // after 0x68E540's SetDepthStencilSurface
static bool  g_layoutBad[3];          // its projection did not look like the client's: never replayed
static bool  g_saidLayoutBad[3];

// --- vertex shader classification (pointer -> layout), filled at creation
struct VsSlot { const void* key; BYTE layout; };
static VsSlot g_vsSlots[8192];
static unsigned g_vsClassified[3];

static VsSlot* VsFind(const void* key, bool insert)
{
    unsigned i = ((DWORD)key >> 4) & 8191;
    for (unsigned n = 0; n < 8192; ++n, i = (i + 1) & 8191) {
        if (g_vsSlots[i].key == key) return &g_vsSlots[i];
        if (!g_vsSlots[i].key) {
            if (!insert) return NULL;
            g_vsSlots[i].key = key;
            return &g_vsSlots[i];
        }
    }
    return NULL;
}

// Where the shader's view -> clip projection lives, from its byte code: the
// instructions that write the position output. vs_3_0 declares it (dcl_position
// oN), vs_2_0 writes oPos.
static BYTE ClassifyVs(const DWORD* code)
{
    if (!code || !Readable(code, 8)) return kLayoutNone;
    DWORD ver = code[0];
    bool v3 = ver == 0xFFFE0300;
    if (!v3 && ver != 0xFFFE0200) return kLayoutNone;
    int posOut = v3 ? -1 : 0;
    int dp4[4] = { -1, -1, -1, -1 };
    int madBase = -1;
    for (int i = 1; i < 16384;) {
        if (!Readable(code + i, 4)) return kLayoutNone;
        DWORD t = code[i];
        DWORD op = t & 0xFFFF;
        if (op == 0xFFFF) break;
        if (op == 0xFFFE) { i += 1 + ((t >> 16) & 0x7FFF); continue; }
        int n = (t >> 24) & 0xF;
        const DWORD* a = code + i + 1;
        if (!Readable(a, n * 4)) return kLayoutNone;
        if (op == 0x1F) {                                   // dcl
            DWORD rt = ((a[1] >> 28) & 7) | ((a[1] >> 8) & 0x18);
            if (v3 && n >= 2 && (a[0] & 0x1F) == 0 && rt == 6) posOut = a[1] & 0x7FF;
        } else if (op != 0x51 && op != 0x30 && op != 0x2F && n >= 1) {   // not def / defi / defb
            DWORD rt = ((a[0] >> 28) & 7) | ((a[0] >> 8) & 0x18);
            bool pos = v3 ? (rt == 6 && (int)(a[0] & 0x7FF) == posOut) : (rt == 4 && (a[0] & 0x7FF) == 0);
            if (pos) {
                DWORD mask = (a[0] >> 16) & 0xF;
                int c = -1, consts = 0;
                for (int k = 1; k < n; ++k) {
                    DWORD st = ((a[k] >> 28) & 7) | ((a[k] >> 8) & 0x18);
                    if (st == 2) { c = a[k] & 0x7FF; ++consts; }
                }
                if (op == 9 && consts == 1 && (mask == 1 || mask == 2 || mask == 4 || mask == 8))
                    dp4[mask == 1 ? 0 : mask == 2 ? 1 : mask == 4 ? 2 : 3] = c;
                else if (op == 4 && mask == 0xF && consts >= 1)
                    madBase = c - 3;
                else
                    return kLayoutNone;
            }
        }
        i += 1 + n;
    }
    if (dp4[0] == 2 && dp4[1] == 3 && dp4[2] == 4 && dp4[3] == 5) return kLayoutT;
    if (madBase == 4 && dp4[0] < 0) return kLayoutR;
    return kLayoutNone;
}

// --- the recording
enum { kRecF = 1, kRecI = 2, kRecB = 3, kRecDraw = 4 };
struct RecHead { WORD type; WORD count; DWORD start; };
struct DrawRec {
    IDirect3DVertexShader9* vs;
    IDirect3DVertexDeclaration9* decl;
    IDirect3DVertexBuffer9* vb[4];
    UINT offset[4], stride[4];
    IDirect3DIndexBuffer9* ib;
    IDirect3DBaseTexture9* tex;          // alpha-tested draws only
    DWORD prim;
    INT base;
    UINT minIndex, numVerts, start, count;
    BYTE indexed, layout, alphaRef;
    BYTE space;                          // 0 = the camera's own draw; k = the game's shadow scene, cascade k - 1
    BYTE dyn;                            // reads a dynamic vertex or index buffer (rewritten within a frame)
};
static const size_t kCapLimit = 96u << 20;
static BYTE*  g_cap = NULL;
static size_t g_capLen = 0, g_capSize = 0;
static bool   g_capOverflow = false;
static unsigned g_capDraws = 0, g_capByLayout[3], g_capSkipProj = 0, g_capSkipFvf = 0;
static unsigned g_capDyn[2];           // draws reading a dynamic buffer: the camera's, the shadow scene's
static unsigned g_dynSkipped = 0;      // of them, left out of the last replay

// Whether a buffer was made dynamic. The game rewrites dynamic buffers (discard /
// no-overwrite rings) during the frame, so a draw recorded early and replayed at
// our pass may read other vertices: garbage triangles in the shadow map. A small
// cache per frame keeps GetDesc off most draws.
static void* g_dynKey[64];
static BYTE  g_dynVal[64];
static bool IsDynamic(IUnknown* buf, bool vertex)
{
    if (!buf) return false;
    unsigned h = (unsigned)(((UINT_PTR)buf >> 4) & 63);
    if (g_dynKey[h] == buf) return g_dynVal[h] != 0;
    DWORD usage = 0;
    if (vertex) { D3DVERTEXBUFFER_DESC d; if (SUCCEEDED(((IDirect3DVertexBuffer9*)buf)->GetDesc(&d))) usage = d.Usage; }
    else        { D3DINDEXBUFFER_DESC d;  if (SUCCEEDED(((IDirect3DIndexBuffer9*)buf)->GetDesc(&d)))  usage = d.Usage; }
    g_dynKey[h] = buf;
    g_dynVal[h] = (usage & D3DUSAGE_DYNAMIC) ? 1 : 0;
    return g_dynVal[h] != 0;
}
static float  g_capInitF[256][4];     // the constants when recording began
static int    g_capInitI[16][4];
static BOOL   g_capInitB[16];
static float  g_capRunF[256][4];      // ... kept current while recording
static bool   g_capProjSeen[3];
static float  g_capProj[3][4][4];     // the first draw's projection registers, per layout

// The game's own shadow scene (see "casters from the sun's side" below): while
// it draws for cascade k, g_lightSpace = k + 1 and its draws are recorded, not
// drawn. Its view space is the light's: the first draw's matrices say how it
// maps to the world.
struct LightSpace {
    bool  seen, ok, bad;
    float center[3], extent, cam[3];  // what we asked the game for (centre in world yards)
    float toWorld[16];                // the shaders' view space -> world (row vectors), signs folded in
    float upload[4][4];               // the first draw's c2..c5
    float orthoScale;                 // its projection's x scale (1 / half width), for the log
    int   relative;                   // its world was camera-relative
    unsigned calls, draws, alpha, otherLayout, otherProj, glow;
    bool  atlas;                      // its cascade of the atlas is cleared and drawn into now
    bool  wOk;                        // W is known
    double W[16];                     // world -> its clip (row vectors): the cascade we look up
};
static LightSpace g_ls[2];
static int g_lsCount = 0;             // cascades the scene was asked for this frame
static int g_terrReady = 0;           // this frame's terrain matrices: 0 not yet, 1 ready, -1 none
static float g_terrRegs[2][4][4];
static unsigned g_terrDraws = 0;
static int      g_farState = 0;        // this frame's far map: 0 not started, 1 being drawn, -1 none
static unsigned g_farDraws = 0;
static int  g_lightSpace = 0;         // the game's shadow scene is drawing cascade g_lightSpace - 1
static bool g_lsDone     = false;     // it ran this frame for every cascade, no fault
static unsigned g_lsClears = 0;       // its clears, swallowed
static bool g_lsOwnArm   = false;     // the scene's run started the recording (it ran after our pass)
static const char* g_lsSkip = "not run yet";   // why it did not run, for the log
static const char* g_lsSkipSaid = NULL;
static unsigned g_lsSkipLogs = 0;
static bool g_saidLsBad[2];
static bool g_saidLsOk[2];
static unsigned g_lsEvents = 0;       // frames that lost casters, logged (capped)
static unsigned g_lsLastDraws[2];
static float g_prevShift[2];          // how far each cascade centre moved last frame (yards)
static void Log(const char* fmt, ...);
#define LS_EVENT(...) do { if (g_lsEvents < 400) { ++g_lsEvents; Log(__VA_ARGS__); } } while (0)

// The light's matrices at the first draw. The client's: the CGxDevice view and
// projection (the test sets its own).
static bool Finite(const float* v, int n);
static bool ReadGxNow(float* view, float* proj);
static bool (*g_lsReadGx)(float* view, float* proj) = ReadGxNow;

static bool CapReserve(size_t n)
{
    if (g_capOverflow) return false;
    if (g_capLen + n > g_capSize) {
        size_t want = g_capSize ? g_capSize * 2 : (size_t)1 << 20;
        while (want < g_capLen + n) want *= 2;
        BYTE* p = want <= kCapLimit ? (BYTE*)realloc(g_cap, want) : NULL;
        if (!p) {
            g_capOverflow = true;
            g_capturing = false;              // a gap in the log: stop, keep what is consistent
            return false;
        }
        g_cap = p;
        g_capSize = want;
    }
    return true;
}

static void CapConst(WORD type, UINT start, const void* data, UINT count, UINT bytesEach)
{
    if (!count || count > 0xFFFF) return;
    size_t bytes = (size_t)count * bytesEach;
    if (!CapReserve(sizeof(RecHead) + bytes)) return;
    RecHead h = { type, (WORD)count, start };
    memcpy(g_cap + g_capLen, &h, sizeof(h));
    memcpy(g_cap + g_capLen + sizeof(h), data, bytes);
    g_capLen += sizeof(h) + bytes;
}

static void ReleaseDrawRec(DrawRec& r)
{
    RELEASE(r.vs); RELEASE(r.decl); RELEASE(r.ib); RELEASE(r.tex);
    for (int s = 0; s < 4; ++s) RELEASE(r.vb[s]);
}

static void ReadDrawState()
{
    BYTE* gx = kGxDevice;
    DWORD vi = gx ? *(DWORD*)(gx + kGx_ViewIndex) : kGx_ViewDepth;
    if (vi < kGx_ViewDepth) memcpy(g_drawView, gx + kGx_ViewBase + vi * kGx_ViewStride, 64);
    memcpy(g_drawCam, kCameraPos, 12);
    g_drawSeen = true;
}

static void DropRecording()
{
    size_t pos = 0;
    while (pos + sizeof(RecHead) <= g_capLen) {
        RecHead* h = (RecHead*)(g_cap + pos);
        pos += sizeof(RecHead);
        if (h->type == kRecDraw) { ReleaseDrawRec(*(DrawRec*)(g_cap + pos)); pos += sizeof(DrawRec); }
        else pos += (size_t)h->count * (h->type == kRecB ? 4 : 16);
    }
    g_capLen = 0;
    g_capOverflow = false;
    g_capturing = false;
    g_capDraws = g_capSkipProj = g_capSkipFvf = 0;
    memset(g_capByLayout, 0, sizeof(g_capByLayout));
    memset(g_capDyn, 0, sizeof(g_capDyn));
    memset(g_dynKey, 0, sizeof(g_dynKey));
    memset(g_capProjSeen, 0, sizeof(g_capProjSeen));
    memset(g_ls, 0, sizeof(g_ls));
    g_lsCount = 0;
    g_terrReady = 0;
    g_terrDraws = 0;
    g_farState = 0;
    g_farDraws = 0;
    g_lsDone = false;
    g_lsClears = 0;
}

static void DrawTerrainNow(IDirect3DDevice9* d, bool indexed, D3DPRIMITIVETYPE prim, INT base, UINT minIndex,
                           UINT numVerts, UINT start, UINT count);
static bool OwnBegin(IDirect3DDevice9* dev, bool hold);
static void RecheckDeviceHooks(IDirect3DDevice9* dev, const char* when);
static bool SyncTrackedConsts(IDirect3DDevice9* d, UINT reg, UINT count);
static void OwnEnd();
static void DrawFarNow(IDirect3DDevice9* d, bool indexed, D3DPRIMITIVETYPE prim, INT base, UINT minIndex,
                       UINT numVerts, UINT start, UINT count, BYTE layout);
static void FarDrawInside(IDirect3DDevice9* d, bool indexed, D3DPRIMITIVETYPE prim, INT base, UINT minIndex,
                          UINT numVerts, UINT start, UINT count, BYTE layout);

// The game's casters cover the models and buildings this frame: the camera's
// own model draws are then not needed (terrain still comes from the camera).
static bool LightCastersCover()
{
    return g_lsDone && !g_ls[0].bad && !g_ls[1].bad;
}

// The shadow map is being drawn as the game draws: every cascade of the game's
// shadow scene drew into the atlas and its light space is known. Terrain from
// the camera then goes in as it is drawn, and our pass looks the map up in the
// game's light spaces.
static bool LightMapLive(int count)
{
    if (!LightCastersCover() || count < 1 || g_lsCount < count)
        return false;
    for (int c = 0; c < count; ++c)
        if (!g_ls[c].atlas || !g_ls[c].ok || !g_ls[c].wOk || g_ls[c].bad)
            return false;
    return true;
}

static void ArmCapture(IDirect3DDevice9* dev)
{
    DropRecording();
    g_capDev = dev;
    if (!g_active || !SM_ON || !g_ownDepth || g_failed || !g_smHooked)
        return;
    if (FAILED(dev->GetVertexShaderConstantF(0, &g_capInitF[0][0], 256)) ||
        FAILED(dev->GetVertexShaderConstantI(0, &g_capInitI[0][0], 16)) ||
        FAILED(dev->GetVertexShaderConstantB(0, g_capInitB, 16)))
        return;
    memcpy(g_capRunF, g_capInitF, sizeof(g_capRunF));
    g_capturing = true;
}

// Adds the draw as the device holds it now. false = not recorded.
static bool AppendDraw(IDirect3DDevice9* d, bool indexed, D3DPRIMITIVETYPE prim, INT base, UINT minIndex,
                       UINT numVerts, UINT start, UINT count, BYTE layout, BYTE space)
{
    if (!CapReserve(sizeof(RecHead) + sizeof(DrawRec)))
        return false;
    DWORD at = 0, ref = 0;
    DrawRec r = {};
    d->GetVertexDeclaration(&r.decl);
    if (!r.decl) { ++g_capSkipFvf; return false; }
    for (UINT s = 0; s < 4; ++s)
        d->GetStreamSource(s, &r.vb[s], &r.offset[s], &r.stride[s]);
    if (indexed) d->GetIndices(&r.ib);
    d->GetRenderState(D3DRS_ALPHATESTENABLE, &at);
    if (at) {
        d->GetRenderState(D3DRS_ALPHAREF, &ref);
        d->GetTexture(0, &r.tex);
    } else if (space) {
        // the shadow scene keeps the materials' blending: a blended layer (fur,
        // hair, tails, leaves drawn soft) casts where its texture is at least half
        // opaque, not as a solid card
        DWORD blend = 0;
        d->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
        if (blend) {
            d->GetTexture(0, &r.tex);
            at = r.tex ? 1 : 0;
            ref = 128;
        }
    }
    r.vs = g_curVs;
    if (r.vs) r.vs->AddRef();
    r.prim = prim; r.base = base; r.minIndex = minIndex; r.numVerts = numVerts; r.start = start; r.count = count;
    r.indexed = indexed ? 1 : 0;
    r.layout = layout;
    r.alphaRef = (BYTE)(at && r.tex ? (ref > 255 ? 255 : ref) : 0);
    r.space = space;
    for (UINT s = 0; s < 4 && !r.dyn; ++s)
        if (r.vb[s] && IsDynamic(r.vb[s], true)) r.dyn = 1;
    if (!r.dyn && r.indexed && IsDynamic(r.ib, false)) r.dyn = 1;
    if (r.dyn) ++g_capDyn[space ? 1 : 0];
    if (!space && g_readDrawState)
        g_readDrawState();
    RecHead h = { kRecDraw, 1, 0 };
    memcpy(g_cap + g_capLen, &h, sizeof(h));
    memcpy(g_cap + g_capLen + sizeof(h), &r, sizeof(r));
    g_capLen += sizeof(h) + sizeof(r);
    ++g_capDraws;
    return true;
}

static void* SavedGxDepth()
{
    __try { return *(void**)kGxSavedDepth; } __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
}

static void CaptureDraw(IDirect3DDevice9* d, bool indexed, D3DPRIMITIVETYPE prim, INT base, UINT minIndex,
                        UINT numVerts, UINT start, UINT count)
{
    BYTE layout = g_curLayout;
    if (layout && g_curDepth != g_depthSurf && g_curDepth != (IDirect3DSurface9*)g_saidWorldDepth) {
        // the world drawing with a depth buffer that is not ours: none of its
        // draws reach the shadow map (and its depth is not what the pass reads)
        g_saidWorldDepth = g_curDepth;
        Log("frame %lu: the world draws with %s %p as its depth buffer (ours is %p, bound from %p, gx saved "
            "%p); the shadow map skips its draws",
            g_frameNo, !g_curDepth ? "no surface" : g_curDepth == g_smSurf ? "the shadow atlas" :
            g_curDepth == g_deadDepth ? "the FREED pre-Reset depth" : "another surface",
            (void*)g_curDepth, (void*)g_depthSurf, g_curDepthFrom, SavedGxDepth());
    }
    if (!layout || g_layoutBad[layout] || !g_curDepth || g_curDepth != g_depthSurf || !count)
        return;
    if (prim != D3DPT_TRIANGLELIST && prim != D3DPT_TRIANGLESTRIP && prim != D3DPT_TRIANGLEFAN)
        return;
    bool farTakes = g_farDistance > 0 && (layout == kLayoutR || g_farModels);
    if (layout == kLayoutT && LightCastersCover() && !farTakes)
        return;                                    // the game's shadow scene drew these from the sun
    DWORD z = 0, zw = 0, blend = 0;
    d->GetRenderState(D3DRS_ZENABLE, &z);
    d->GetRenderState(D3DRS_ZWRITEENABLE, &zw);
    d->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    if (!z || !zw || blend)
        return;
    // one projection per layout per frame: a draw with another (a special pass)
    // is left out rather than replayed with the wrong space
    if (!g_capProjSeen[layout])
        SyncTrackedConsts(d, kLayoutBase[layout], 4);  // the first draw: the device's projection, not a stale copy
    const float* proj = g_capRunF[kLayoutBase[layout]];
    if (!g_capProjSeen[layout]) {
        memcpy(g_capProj[layout], proj, sizeof(g_capProj[layout]));
        g_capProjSeen[layout] = true;
    } else if (memcmp(g_capProj[layout], proj, sizeof(g_capProj[layout])) != 0) {
        ++g_capSkipProj;
        return;
    }
    if (layout == kLayoutR && LightMapLive(g_lsCount)) {
        DrawTerrainNow(d, indexed, prim, base, minIndex, numVerts, start, count);   // the far map too
        return;
    }
    if (farTakes) {
        DrawFarNow(d, indexed, prim, base, minIndex, numVerts, start, count, layout);
        if (layout == kLayoutT && LightCastersCover())
            return;
    }
    if (AppendDraw(d, indexed, prim, base, minIndex, numVerts, start, count, layout, 0))
        ++g_capByLayout[layout];
}

// The light's view space, from the first draw of a cascade: the projection the
// shader got (c2..c5, transposed) against the CGxDevice's own (GL style, row
// vectors) gives the sign of each view axis; the view's rigid inverse takes it
// to the world, which is the absolute world or the camera-relative one: the
// view centres the box we asked for, so whichever puts our centre on the axis.
static bool Invert4(const double* m, double* out)
{
    double a[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 8; ++c) a[r][c] = c < 4 ? m[r * 4 + c] : (c - 4 == r ? 1.0 : 0.0);
    for (int c = 0; c < 4; ++c) {
        int piv = c;
        for (int r = c + 1; r < 4; ++r)
            if (fabs(a[r][c]) > fabs(a[piv][c])) piv = r;
        if (fabs(a[piv][c]) < 1e-12) return false;
        if (piv != c)
            for (int k = 0; k < 8; ++k) { double t = a[c][k]; a[c][k] = a[piv][k]; a[piv][k] = t; }
        double d = a[c][c];
        for (int k = 0; k < 8; ++k) a[c][k] /= d;
        for (int r = 0; r < 4; ++r)
            if (r != c) {
                double f = a[r][c];
                if (f != 0)
                    for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k];
            }
    }
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out[r * 4 + c] = a[r][c + 4];
    return true;
}

static DWORD GameRS(IDirect3DDevice9* d, D3DRENDERSTATETYPE st)
{
    int i = g_ownOn ? OwnRSIndex(st) : -1;
    if (i >= 0) return g_game.rs[i];
    DWORD v = 0;
    d->GetRenderState(st, &v);
    return v;
}

// A draw of the game's shadow scene, into its cascade of the atlas now (our
// state is set; the game's vertex shader and its light projection are used as
// they are). Alpha-tested and blended layers cut by texture 0's alpha.
static void DrawLightNow(IDirect3DDevice9* d, bool indexed, D3DPRIMITIVETYPE prim, INT base, UINT minIndex,
                         UINT numVerts, UINT start, UINT count, LightSpace& s)
{
    DWORD ref = 0;
    IDirect3DBaseTexture9* tex = NULL;
    if (GameRS(d, D3DRS_ALPHATESTENABLE)) {
        d->GetRenderState(D3DRS_ALPHAREF, &ref);
        d->GetTexture(0, &tex);
    } else if (GameRS(d, D3DRS_ALPHABLENDENABLE)) {
        d->GetTexture(0, &tex);
        ref = 128;
    }
    bool alpha = tex != NULL;
    if (tex) tex->Release();
    IDirect3DPixelShader9* want = alpha ? g_psSmAlpha : g_psSmSolid;
    if (want != g_ownPs) { g_realSetPS(d, want); g_ownPs = want; }
    float saved[4] = {};
    if (alpha) {
        d->GetPixelShaderConstantF(0, saved, 1);
        float c0[4] = { (ref > 255 ? 255 : ref) / 255.0f, 0, 0, 0 };
        d->SetPixelShaderConstantF(0, c0, 1);
    }
    if (indexed) g_realDrawIdx(d, prim, base, minIndex, numVerts, start, count);
    else         g_realDrawPrim(d, prim, start, count);
    if (alpha) d->SetPixelShaderConstantF(0, saved, 1);
    ++s.draws;
    if (alpha) ++s.alpha;
    ++g_capDraws;
}

static bool ValidateLightSpace(LightSpace& s)
{
    float V[16], P[16];
    if (!g_lsReadGx(V, P))
        return false;
    float U[4][4];
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
            U[row][col] = s.upload[col][row];
    s.orthoScale = P[0];
    // an orthographic projection, the shader's the same up to axis signs
    bool ortho = fabsf(P[3]) < 1e-4f && fabsf(P[7]) < 1e-4f && fabsf(P[11]) < 1e-4f && fabsf(P[15] - 1) < 1e-4f &&
                 fabsf(P[0]) > 1e-6f && fabsf(P[5]) > 1e-6f && fabsf(P[10]) > 1e-9f;
    bool same = ortho &&
                fabsf(fabsf(U[0][0]) - fabsf(P[0])) <= 0.02f * fabsf(P[0]) &&
                fabsf(fabsf(U[1][1]) - fabsf(P[5])) <= 0.02f * fabsf(P[5]) &&
                fabsf(U[0][3]) < 1e-4f && fabsf(U[1][3]) < 1e-4f && fabsf(U[2][3]) < 1e-4f &&
                fabsf(U[3][3] - 1) < 1e-3f && fabsf(U[2][2]) > 1e-9f;
    // a rigid view
    double rowLen[3], dots = 0;
    for (int i = 0; i < 3; ++i) {
        rowLen[i] = sqrt((double)V[i * 4] * V[i * 4] + (double)V[i * 4 + 1] * V[i * 4 + 1] +
                         (double)V[i * 4 + 2] * V[i * 4 + 2]);
    }
    for (int i = 0; i < 3; ++i)
        for (int j = i + 1; j < 3; ++j)
            dots += fabs((double)V[i * 4] * V[j * 4] + (double)V[i * 4 + 1] * V[j * 4 + 1] +
                         (double)V[i * 4 + 2] * V[j * 4 + 2]);
    bool rigid = fabs(rowLen[0] - 1) < 1e-3 && fabs(rowLen[1] - 1) < 1e-3 && fabs(rowLen[2] - 1) < 1e-3 &&
                 dots < 3e-3 && fabsf(V[3]) < 1e-4f && fabsf(V[7]) < 1e-4f && fabsf(V[11]) < 1e-4f;
    // where our centre lands, absolute and camera-relative
    double axisOff[2];
    for (int mode = 0; mode < 2; ++mode) {
        double c[3];
        for (int i = 0; i < 3; ++i) c[i] = s.center[i] - (mode ? s.cam[i] : 0.0f);
        double vx = c[0] * V[0] + c[1] * V[4] + c[2] * V[8] + V[12];
        double vy = c[0] * V[1] + c[1] * V[5] + c[2] * V[9] + V[13];
        axisOff[mode] = sqrt(vx * vx + vy * vy);
    }
    double tol = 2.0 + 0.02 * s.extent;
    s.relative = axisOff[0] <= tol ? 0 : axisOff[1] <= tol ? 1 : -1;
    if (!same || !rigid || s.relative < 0) {
        int k = (int)(&s - g_ls);
        if (!g_saidLsBad[k])
            Log("game shadow scene, cascade %d: its light space is not understood (ortho %d, shader matches %d, "
                "rigid view %d, our centre %.1f yd off its axis absolute / %.1f camera-relative; shader x %.5f y "
                "%.5f z %.5f w %.3f vs x %.5f y %.5f z %.5f); the camera's own model draws stand in",
                k, ortho ? 1 : 0, same ? 1 : 0, rigid ? 1 : 0, axisOff[0], axisOff[1], U[0][0], U[1][1], U[2][2],
                U[3][3], P[0], P[5], P[10]);
        g_saidLsBad[k] = true;
        return false;
    }
    float sg[3] = { (U[0][0] < 0) == (P[0] < 0) ? 1.0f : -1.0f, (U[1][1] < 0) == (P[5] < 0) ? 1.0f : -1.0f,
                    (U[2][2] < 0) == (P[10] < 0) ? 1.0f : -1.0f };
    // shader view = CGx view with the axis signs; world = CGx view . inverse(V) (+ camera)
    for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i) s.toWorld[j * 4 + i] = sg[j] * V[i * 4 + j];
        s.toWorld[j * 4 + 3] = 0;
    }
    for (int i = 0; i < 3; ++i)
        s.toWorld[12 + i] = -(V[12] * V[i * 4 + 0] + V[13] * V[i * 4 + 1] + V[14] * V[i * 4 + 2]) +
                            (s.relative ? s.cam[i] : 0.0f);
    s.toWorld[15] = 1;
    // world -> its clip: inverse(toWorld) . U (row vectors)
    {
        double tw[16], inv[16], u[16];
        for (int i = 0; i < 16; ++i) tw[i] = s.toWorld[i];
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) u[r * 4 + c] = U[r][c];
        s.wOk = Invert4(tw, inv);
        if (s.wOk)
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c) {
                    double v = 0;
                    for (int k2 = 0; k2 < 4; ++k2) v += inv[r * 4 + k2] * u[k2 * 4 + c];
                    s.W[r * 4 + c] = v;
                }
    }
    int k = (int)(&s - g_ls);
    if (!g_saidLsOk[k])
        Log("game shadow scene, cascade %d: light space accepted (%s world, axis signs %+.0f %+.0f %+.0f, ortho "
            "half width %.1f yd for the %.1f we asked)", k, s.relative ? "camera-relative" : "absolute", sg[0],
            sg[1], sg[2], 1.0f / fabsf(P[0]), s.extent);
    g_saidLsOk[k] = true;
    return true;
}

// A draw of the game's shadow scene: recorded with its cascade, never drawn.
static void CaptureLightDraw(IDirect3DDevice9* d, bool indexed, D3DPRIMITIVETYPE prim, INT base, UINT minIndex,
                             UINT numVerts, UINT start, UINT count)
{
    LightSpace& s = g_ls[g_lightSpace - 1];
    ++s.calls;
    if (!g_capturing || s.bad || !count)
        return;
    if (prim != D3DPT_TRIANGLELIST && prim != D3DPT_TRIANGLESTRIP && prim != D3DPT_TRIANGLEFAN)
        return;
    if (g_curLayout != kLayoutT) { ++s.otherLayout; return; }
    DWORD blend = GameRS(d, D3DRS_ALPHABLENDENABLE), dst = 0;
    if (blend) {
        d->GetRenderState(D3DRS_DESTBLEND, &dst);
        if (dst == D3DBLEND_ONE) { ++s.glow; return; }      // additive: light, not matter
    }
    if (!s.seen)
        SyncTrackedConsts(d, kLayoutBase[kLayoutT], 4);  // the cascade's first draw: the device's projection
    const float* proj = g_capRunF[kLayoutBase[kLayoutT]];
    if (!s.seen) {
        memcpy(s.upload, proj, sizeof(s.upload));
        s.seen = true;
        s.ok = ValidateLightSpace(s);
        if (!s.ok) {
            s.bad = true;
            float dev4[4][4];
            if (!g_saidLsDevice && SUCCEEDED(d->GetVertexShaderConstantF(kLayoutBase[kLayoutT], &dev4[0][0], 4))) {
                // the projection we tracked against the one the device holds: a
                // difference means the game's uploads got past our hooks
                g_saidLsDevice = true;
                Log("game shadow scene refused: tracked c2..c5 %s the device's (device %.5f %.5f %.5f %.5f / %.5f "
                    "%.5f %.5f %.5f / %.5f %.5f %.5f %.5f / %.5f %.5f %.5f %.5f)",
                    memcmp(dev4, s.upload, sizeof(dev4)) == 0 ? "match" : "DIFFER FROM", dev4[0][0], dev4[0][1],
                    dev4[0][2], dev4[0][3], dev4[1][0], dev4[1][1], dev4[1][2], dev4[1][3], dev4[2][0], dev4[2][1],
                    dev4[2][2], dev4[2][3], dev4[3][0], dev4[3][1], dev4[3][2], dev4[3][3]);
            }
            return;
        }
    } else if (memcmp(s.upload, proj, sizeof(s.upload)) != 0) {
        // the same projection re-uploaded with rounding noise is the same space
        bool close = true;
        for (int i = 0; i < 16 && close; ++i) {
            float a = (&s.upload[0][0])[i], b = proj[i];
            close = fabsf(a - b) <= 1e-5f + 1e-4f * fabsf(a);
        }
        if (!close) { ++s.otherProj; return; }
    }
    if (s.atlas && g_ownOn) {
        DrawLightNow(d, indexed, prim, base, minIndex, numVerts, start, count, s);
        return;
    }
    if (AppendDraw(d, indexed, prim, base, minIndex, numVerts, start, count, kLayoutT, (BYTE)g_lightSpace)) {
        ++s.draws;
        if (((const DrawRec*)(g_cap + g_capLen - sizeof(DrawRec)))->tex) ++s.alpha;
    }
}

// --- the device hooks
// ============================================================ point lights
// Like WoW Forever: one list of every point light in the scene, built once a
// frame from the engine's own light data, each light with a stable identity
// (its CM2Light), whatever drew before our pass. docs/POINT_LIGHTS_RE.md,
// "Scene lights":
//   * the M2 scene (*0xCD754C) keeps every linked point light (models' M2 light
//     blocks, and others the engine links) in a 64 x 64 grid of lists at
//     [scene+0x24] (20-yd cells, wrapped; next at light+0x68). The engine's own
//     pick (0x81E400) takes a light when [light+0] is 0 or its update stamp
//     [light+4] equals the scene's [scene+0x14]; the same test here.
//   * map lights (CMapLight: a CM2Light at +0x58) are not in the grid: the map
//     hands them to each lit object's CM2Lighting through AddLight (0x834F60),
//     whose call sites are ours: a light added to a world-scene lighting is
//     copied (it may be a stack temporary).
//   * falloff: full out to the light's attenuation start, a smoothstep to 0 at
//     its end (Forever's model/world lights). M2 lights take start/end from
//     their M2 light block (the file's attenuation tracks, which 3.3.5 itself
//     never reads: its lights all keep the constructor's 0 + 0.7 d + 0.03 d^2);
//     other lights get start/end from their coefficients (full strength where
//     1/(a + b d + c d^2) = 1, 0 where it has fallen to 10%).
// A light missing from a frame (a model not animated that frame) is held for
// kPlHold frames with its last values, so nothing blinks.
struct PlLight {
    const void* id;
    float w[3], col[3], start, end;
    unsigned seen;                     // the collect that last saw it
    BYTE src;                          // 1 = scene grid, 2 = map (AddLight)
};
enum { kPlCap = 512, kPlHold = 3, kPlLooseCap = 128 };
static PlLight  g_pl[kPlCap];
static int      g_plCount = 0;
static unsigned g_plFrame = 0;         // collects so far
static unsigned g_plCollectedAt = 0xFFFFFFFF;   // g_frameNo of the last collect
static unsigned g_plGrid = 0, g_plMap = 0, g_plHeld = 0, g_plFromBlock = 0, g_plFaults = 0;
static bool     g_plSceneOk = false;   // the scene layout checked against this client
static bool     g_plHookOk = false;    // the AddLight call sites are ours
static IDirect3DPixelShader9* g_psPl = NULL;
static PlLight  g_plLoose[kPlLooseCap];   // map lights handed out since the last collect
static int      g_plLooseN = 0;

static const DWORD kM2SceneGlobal = 0x00CD754C;
static const DWORD kAddLight      = 0x00834F60;   // CM2Lighting::AddLight (thiscall, light; ret 4)
static const BYTE  kAddLightSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0x53, 0x8B, 0x5D, 0x08, 0x83, 0x7B, 0x60, 0x00 };
static const DWORD kSelectLights  = 0x0081E400;   // CM2Scene: lights for a CM2Lighting (list +0x20, grid +0x24)
static const BYTE  kSelectLightsSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x20, 0x53, 0x8B, 0xD9, 0x56, 0x8B, 0x73, 0x20, 0x85, 0xF6 };
static const DWORD kModelLights   = 0x00828A90;   // model light update: runtime [m+0x1D0], file [geo+0x10C]
static const BYTE  kModelLightsSig[] = { 0x8B, 0xB3, 0xD0, 0x01, 0x00, 0x00, 0x8B, 0x87, 0x0C, 0x01, 0x00, 0x00 };
static const DWORD kPoseAllWalk   = 0x0081C9EA;   // the active model list: [scene+0x28], next at m+0x44
static const BYTE  kPoseAllWalkSig[] = { 0x8B, 0x4E, 0x28, 0x85, 0xC9, 0x74, 0x0E, 0x8B, 0x79, 0x44 };
static const DWORD kAddLightSites[] = { 0x004E3B72, 0x004E3BA7, 0x007B172B, 0x007B3F48, 0x007B3FA4, 0x007B7BE5,
                                        0x007C3DC8, 0x007CFDA5, 0x007D50DE, 0x0081E41B, 0x0081E556, 0x009600C8 };
typedef void (__thiscall* AddLight_t)(void*, void*);
static AddLight_t g_plAddReal = (AddLight_t)kAddLight;   // (the offline test stands in)

// CM2Light (0x834A40 constructs it)
enum { kL_Scene = 0x00, kL_Stamp = 0x04, kL_Type = 0x08, kL_Pos = 0x0C, kL_Diffuse = 0x3C, kL_Att = 0x54,
       kL_Visible = 0x60, kL_Next = 0x68 };
// CM2Scene, CM2Model, the in-memory M2 header (offsets fixed up to pointers)
enum { kS_Stamp = 0x14, kS_Grid = 0x24, kS_Active = 0x28, kM_Next = 0x44, kM_Shared = 0x2C, kM_Lights = 0x1D0,
       kRd_Flags = 0x08, kRd_Header = 0x150, kH_LightCount = 0x108, kH_Lights = 0x10C,
       kRtStride = 0xD4, kRtHas = 0x64, kRtLight = 0x68, kFileStride = 0x9C, kFileAttStart = 0x60, kFileAttEnd = 0x74 };

// The world's M2 scene; a pointer so the offline test can stand in. Reads in
// the collect are guarded by one __try (a light freed under us faults there).
static BYTE* PlSceneNow() { return *(BYTE**)kM2SceneGlobal; }   // only once the signatures matched
static BYTE* (*g_plSceneFn)() = PlSceneNow;

static bool PlFinite3(const float* v) { return _finite(v[0]) && _finite(v[1]) && _finite(v[2]); }

// Where 1/(a + b d + c d^2) is 1 (start) and 10% (end).
static void PlRangeFromAtt(float a, float b, float c, float& start, float& end)
{
    float d[2];
    for (int k = 0; k < 2; ++k) {
        float K = k ? 10.0f : 1.0f, r;
        if (a >= K) r = 0;
        else if (c > 1e-6f) r = (-b + sqrtf(b * b + 4 * c * (K - a))) / (2 * c);
        else if (b > 1e-6f) r = (K - a) / b;
        else r = 0;
        d[k] = _finite(r) && r > 0 ? r : 0;
    }
    start = d[0]; end = d[1];
    if (!(end > 0.5f)) { start = 1.0f; end = 8.0f; }       // no usable falloff: a lamp's size
    if (start > end * 0.8f) start = end * 0.8f;
}

// A track's first value (any sequence): attenuation start/end are static in
// practice. M2Track: values = {count, ptr} at +0x0C/+0x10, one {count, ptr}
// per sequence, pointers fixed up on load (the engine's own float track read,
// 0x82B340, goes straight through them). Called under PlCollect's __try.
static bool PlTrackFirst(const BYTE* track, float& out)
{
    DWORD n = *(const DWORD*)(track + 0x0C);
    const DWORD* seqs = *(const DWORD* const*)(track + 0x10);
    if (!n || n > 4096 || !seqs) return false;
    for (DWORD s = 0; s < n; ++s) {
        const float* v = (const float*)seqs[s * 2 + 1];
        if (seqs[s * 2] && v && _finite(*v)) { out = *v; return true; }
    }
    return false;
}

// start/end from the M2 light blocks of every animated model: CM2Light -> range.
struct PlRange { const void* id; float start, end; };
static PlRange g_plRanges[1024];       // open addressing on the light's address
static unsigned g_plRangeN = 0;

static unsigned PlHash(const void* p) { return ((DWORD)p >> 3) * 2654435761u >> 22; }   // 0..1023

static void PlReadBlocks(BYTE* scene)
{
    memset(g_plRanges, 0, sizeof(g_plRanges));
    g_plRangeN = 0;
    BYTE* m = *(BYTE**)(scene + kS_Active);
    for (int guard = 0; m && guard < 8192; ++guard, m = *(BYTE**)(m + kM_Next)) {
        BYTE* rd = *(BYTE**)(m + kM_Shared);
        if (!rd || (*(DWORD*)(rd + kRd_Flags) & 3) != 3) continue;
        BYTE* hdr = *(BYTE**)(rd + kRd_Header);
        if (!hdr) continue;
        DWORD n = *(DWORD*)(hdr + kH_LightCount);
        BYTE* file = *(BYTE**)(hdr + kH_Lights);
        BYTE* rt = *(BYTE**)(m + kM_Lights);
        if (!n || n > 64 || !file || !rt) continue;
        for (DWORD i = 0; i < n; ++i) {
            float s = 0, e = 0;
            if (!PlTrackFirst(file + i * kFileStride + kFileAttStart, s) ||
                !PlTrackFirst(file + i * kFileStride + kFileAttEnd, e))
                continue;
            if (!(s >= 0) || !(e > 0.25f) || e > 200.0f) continue;
            if (s > e * 0.95f) s = e * 0.95f;
            const void* id = rt + i * kRtStride + kRtLight;
            unsigned h = PlHash(id);
            for (int probe = 0; probe < 1024; ++probe, h = (h + 1) & 1023)
                if (!g_plRanges[h].id || g_plRanges[h].id == id) {
                    if (!g_plRanges[h].id) ++g_plRangeN;
                    g_plRanges[h].id = id; g_plRanges[h].start = s; g_plRanges[h].end = e;
                    break;
                }
            if (g_plRangeN >= 900) return;
        }
    }
}

static const PlRange* PlRangeOf(const void* id)
{
    unsigned h = PlHash(id);
    for (int probe = 0; probe < 1024; ++probe, h = (h + 1) & 1023) {
        if (!g_plRanges[h].id) return NULL;
        if (g_plRanges[h].id == id) return &g_plRanges[h];
    }
    return NULL;
}

// One light into the frame's list: refreshed if known, added if not.
static void PlUpsert(const PlLight& l)
{
    for (int i = 0; i < g_plCount; ++i)
        if (g_pl[i].id == l.id) { g_pl[i] = l; return; }
    if (g_plCount < kPlCap) g_pl[g_plCount++] = l;
}

// A CM2Light's values, or false when it is no lit point light.
static bool PlRead(const BYTE* L, BYTE src, PlLight& out)
{
    if (*(const DWORD*)(L + kL_Type) != 1 || !*(const DWORD*)(L + kL_Visible)) return false;
    const float* pos = (const float*)(L + kL_Pos);
    const float* col = (const float*)(L + kL_Diffuse);
    if (!PlFinite3(pos) || !PlFinite3(col)) return false;
    float m = col[0] > col[1] ? col[0] : col[1];
    if (col[2] > m) m = col[2];
    if (!(m > 0.004f) || m > 1000.0f) return false;
    out.id = L;
    memcpy(out.w, pos, 12);
    memcpy(out.col, col, 12);
    const PlRange* r = src == 1 ? PlRangeOf(L) : NULL;
    if (r) { out.start = r->start; out.end = r->end; ++g_plFromBlock; }
    else {
        const float* att = (const float*)(L + kL_Att);
        PlRangeFromAtt(att[0], att[1], att[2], out.start, out.end);
    }
    out.src = src;
    return true;
}

// The frame's scene lights, once a frame (the pass and the fog volume share it).
static void PlCollect()
{
    if (g_plCollectedAt == g_frameNo) return;
    g_plCollectedAt = g_frameNo;
    ++g_plFrame;
    g_plGrid = g_plMap = g_plHeld = g_plFromBlock = 0;
    BYTE* scene = g_plSceneOk ? g_plSceneFn() : NULL;
    __try {
        if (scene) {
            DWORD stamp = *(DWORD*)(scene + kS_Stamp);
            BYTE** grid = *(BYTE***)(scene + kS_Grid);
            PlReadBlocks(scene);
            if (grid && Readable(grid, 4096 * 4)) {
                int total = 0;
                for (int c = 0; c < 4096 && total < 4096; ++c)
                    for (BYTE* L = grid[c]; L && total < 4096; L = *(BYTE**)(L + kL_Next), ++total) {
                        if (*(BYTE**)(L + kL_Scene) && (*(BYTE**)(L + kL_Scene) != scene ||
                                                        *(DWORD*)(L + kL_Stamp) != stamp))
                            continue;                  // the engine's own pick skips it too
                        PlLight l;
                        if (!PlRead(L, 1, l)) continue;
                        l.seen = g_plFrame;
                        PlUpsert(l);
                        ++g_plGrid;
                    }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // a light or model freed under us: this frame keeps what it had (held)
        if (++g_plFaults == 1 || g_plFaults == 1000) Log("fault 0x%08lX reading the scene's lights (%u so far)%s",
                                                         GetExceptionCode(), g_plFaults,
                                                         g_plFaults >= 1000 ? ": off for this session" : "");
        if (g_plFaults >= 1000) g_plSceneOk = false;
    }
    for (int i = 0; i < g_plLooseN; ++i) {
        PlLight l = g_plLoose[i];
        l.seen = g_plFrame;
        PlUpsert(l);
        ++g_plMap;
    }
    g_plLooseN = 0;
    int k = 0;
    for (int i = 0; i < g_plCount; ++i) {
        if (g_plFrame - g_pl[i].seen > kPlHold) continue;
        if (g_pl[i].seen != g_plFrame) ++g_plHeld;
        g_pl[k++] = g_pl[i];
    }
    g_plCount = k;
}

// CM2Lighting::AddLight, from every call site: map lights reach no grid, so
// those handed to a world-scene object are kept here.
static void __fastcall AddLightHook(void* lighting, void* /*edx*/, void* light)
{
    g_plAddReal(lighting, light);
    if (!g_plHookOk || !g_plOn || !light || !lighting) return;
    __try {
        const BYTE* L = (const BYTE*)light;
        if (*(const void* const*)(L + kL_Scene) || *(const DWORD*)(L + kL_Type) != 1) return;   // grid / sun
        BYTE* scene = g_plSceneOk ? g_plSceneFn() : NULL;
        if (!scene || *(BYTE* const*)lighting != scene) return;      // a portrait, the model preview
        NT_TIB* tib = (NT_TIB*)NtCurrentTeb();
        if (L >= (const BYTE*)tib->StackLimit && L < (const BYTE*)tib->StackBase) return;   // a temporary
        for (int i = 0; i < g_plLooseN; ++i)
            if (g_plLoose[i].id == L) return;
        PlLight l;
        if (g_plLooseN < kPlLooseCap && PlRead(L, 2, l)) g_plLoose[g_plLooseN++] = l;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_plHookOk = false;
    }
}

static void PlInstall()
{
    g_plSceneOk = Sig(kSelectLights, kSelectLightsSig, sizeof(kSelectLightsSig), "scene light pick") &&
                  Sig(kModelLights, kModelLightsSig, sizeof(kModelLightsSig), "model light update") &&
                  Sig(kPoseAllWalk, kPoseAllWalkSig, sizeof(kPoseAllWalkSig), "active model list");
    int hooked = 0;
    if (g_plSceneOk && Sig(kAddLight, kAddLightSig, sizeof(kAddLightSig), "lighting add light"))
        for (size_t i = 0; i < sizeof(kAddLightSites) / sizeof(kAddLightSites[0]); ++i)
            if (CallTargets(kAddLightSites[i], kAddLight) && WriteCall(kAddLightSites[i], (void*)&AddLightHook))
                ++hooked;
    g_plHookOk = hooked > 0;
    Log("point lights: %s; map lights from %d of %u call sites",
        g_plSceneOk ? "from the scene's light grid" : "no scene (signature mismatch): none",
        hooked, (unsigned)(sizeof(kAddLightSites) / sizeof(kAddLightSites[0])));
}

// --- spell and fire light: glowing particles as point lights
// A Wrath bolt, a fireball or a campfire whose model has no light block gives
// the engine no light, so the scene list above never has it. Their glow is
// particles. CParticleEmitter2 writes them in one place (the call at 0x97E86F
// to 0x97E580: thiscall, a vertex descriptor, two more args; ret 0xc) into a
// locked gx buffer, and draws them through 0x97A580 (thiscall: the BUFFER
// object, format, vertex count, index count; ret 0x10), from the emitter's own
// draw (0x97E8A8) or, several emitters in one buffer, from the M2 scene's batch
// pass (0x8210EB). So the particles are read where they are written (a few per
// emitter: the buffer is write-combined memory), and become lights at the draw
// that follows, when that draw blends additively (DESTBLEND ONE): one light
// per emitter at the brightness-weighted centre, in the particles' colour
// times the texture's hue, reaching past their spread. The written positions
// are in VIEW space (the writer applies the view matrix, and 0x97A580 sets the
// view to identity, vt+0xa4 = 0x689050), so they are taken back to the world
// with the view in force at the write. Particles
// draw after our pass, so a frame lights with the previous frame's emitters
// (kept in the world-fixed frame, so a turning camera does not drag them).
// [Lighting] SpellLights (default 0) / SpellLightStrength; follows PointLights.
// OFF by default since 12-20: lights guessed from particles flickered (glowing
// shoulders, a list jumping 48 -> 0 -> 31 a frame), so point lights come only
// from the lights the game itself gives models and buildings, as in Forever.
// The descriptor's dwords: [0] next position, [2] next colour, [8] vertices
// written; [esi+0x8c] of the emitter is vertices per particle.
struct SpLight { float w[3], col[3], r; };
enum { kSpCap = 48 };
static SpLight   g_sp[2][kSpCap];      // [frame & 1]: the frame being drawn, and the one before
static int       g_spN[2] = { 0, 0 };
static int       g_spCur = 0;
static bool      g_spOk = false;       // the call sites are ours
static int       g_spIn = 0;           // inside an emitter draw
static bool      g_spAdd = false;      // its D3D draw blended additively
static float     g_spAlphaW = 1.0f;    // 1 = SRCALPHA source (colour x alpha), 0 = ONE
static float     g_spRefP0 = 0, g_spRefP5 = 0;   // the world camera's projection at our last pass
static unsigned  g_spEmitters = 0, g_spLit = 0, g_spOtherCam = 0;

static const DWORD kEmitterDraw   = 0x0097A580;
static const BYTE  kEmitterDrawSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x50, 0x83, 0x3D, 0x30, 0xD5, 0xB2, 0x00, 0x00 };
static const DWORD kSiteEmitBatch = 0x008210EB;
static const DWORD kSiteEmitOwn   = 0x0097E8A8;
static const DWORD kEmitterFill   = 0x0097E580;
static const DWORD kSiteEmitFill  = 0x0097E86F;

typedef void (__thiscall* EmitterDraw_t)(void*, const void*, int, int, int);
typedef int (__thiscall* EmitterFill_t)(void*, DWORD*, void*, void*);

// particles written but not yet drawn: a few samples per emitter
struct SpSample { float p[3]; DWORD c; };
struct SpFill { int first, n, particles; };
static SpSample  g_spSamp[1024];
static SpFill    g_spFill[64];
static int       g_spSampN = 0, g_spFillN = 0;
static unsigned  g_spFills = 0, g_spSaid = 0;
static float     g_spHue[3] = { 1, 1, 1 };   // the additive draw's texture
static bool      CamNow(float* v2w, float* proj);   // the gx view in force, inverted
static bool ReadMatrices(BYTE* gx, float* view, float* proj);

// Called from the draw hooks while inside an emitter draw: how it blends.
// The hue of a particle texture, from a small mip level (managed textures lock
// for reading), cached. White when it cannot be read.
struct SpHue { IDirect3DBaseTexture9* tex; UINT w, h; D3DFORMAT fmt; float rgb[3]; };
static SpHue g_spHues[64];

static void SpHueRead(IDirect3DTexture9* t, const D3DSURFACE_DESC& top, float* rgb)
{
    DWORD levels = t->GetLevelCount(), level = 0;
    while (level + 1 < levels && (top.Width >> level) > 32 && (top.Height >> level) > 4) ++level;
    D3DSURFACE_DESC d = {};
    D3DLOCKED_RECT lr = {};
    if (FAILED(t->GetLevelDesc(level, &d)) || d.Width > 256 || d.Height > 256) return;
    bool dxt1 = d.Format == D3DFMT_DXT1, dxt35 = d.Format == D3DFMT_DXT3 || d.Format == D3DFMT_DXT5;
    if (!dxt1 && !dxt35 && d.Format != D3DFMT_A8R8G8B8) return;
    if (FAILED(t->LockRect(level, &lr, NULL, D3DLOCK_READONLY))) return;
    double sum[3] = { 0, 0, 0 };
    if (d.Format == D3DFMT_A8R8G8B8) {
        for (UINT y = 0; y < d.Height; ++y) {
            const BYTE* p = (const BYTE*)lr.pBits + y * lr.Pitch;
            for (UINT x = 0; x < d.Width; ++x, p += 4) {
                double a = p[3] / 255.0;
                sum[0] += p[2] * a; sum[1] += p[1] * a; sum[2] += p[0] * a;
            }
        }
    } else {
        UINT bw = d.Width < 4 ? 1 : d.Width / 4, bh = d.Height < 4 ? 1 : d.Height / 4;
        UINT step = dxt1 ? 8 : 16, col = dxt1 ? 0 : 8;
        for (UINT y = 0; y < bh; ++y) {
            const BYTE* p = (const BYTE*)lr.pBits + y * lr.Pitch + col;
            for (UINT x = 0; x < bw; ++x, p += step)
                for (int e = 0; e < 2; ++e) {
                    WORD c = *(const WORD*)(p + 2 * e);
                    sum[0] += (c >> 11) / 31.0; sum[1] += ((c >> 5) & 63) / 63.0; sum[2] += (c & 31) / 31.0;
                }
        }
    }
    t->UnlockRect(level);
    double m = sum[0] > sum[1] ? sum[0] : sum[1];
    if (sum[2] > m) m = sum[2];
    if (m > 0) for (int k = 0; k < 3; ++k) rgb[k] = (float)(sum[k] / m);
}

static void SpTextureHue(IDirect3DDevice9* d, float* rgb)
{
    rgb[0] = rgb[1] = rgb[2] = 1.0f;
    IDirect3DBaseTexture9* base = NULL;
    if (FAILED(d->GetTexture(0, &base)) || !base) return;
    if (base->GetType() == D3DRTYPE_TEXTURE) {
        IDirect3DTexture9* t = (IDirect3DTexture9*)base;
        D3DSURFACE_DESC top = {};
        if (SUCCEEDED(t->GetLevelDesc(0, &top))) {
            SpHue& h = g_spHues[((UINT_PTR)base >> 4) % 64];
            if (h.tex != base || h.w != top.Width || h.h != top.Height || h.fmt != top.Format) {
                h.tex = base; h.w = top.Width; h.h = top.Height; h.fmt = top.Format;
                h.rgb[0] = h.rgb[1] = h.rgb[2] = 1.0f;
                SpHueRead(t, top, h.rgb);
            }
            memcpy(rgb, h.rgb, sizeof(h.rgb));
        }
    }
    base->Release();
}

static void SpNoteBlend(IDirect3DDevice9* d)
{
    DWORD on = FALSE, src = 0, dst = 0;
    d->GetRenderState(D3DRS_ALPHABLENDENABLE, &on);
    d->GetRenderState(D3DRS_SRCBLEND, &src);
    d->GetRenderState(D3DRS_DESTBLEND, &dst);
    if (on && dst == D3DBLEND_ONE && (src == D3DBLEND_ONE || src == D3DBLEND_SRCALPHA)) {
        g_spAdd = true;
        g_spAlphaW = src == D3DBLEND_SRCALPHA ? 1.0f : 0.0f;
        SpTextureHue(d, g_spHue);
    }
}

// Particles -> one light (world-fixed position = vertex + off). false = too faint
// or too spread out to be a lamp. Pure: the offline test calls it.
static bool SpLightFrom(const BYTE* v, DWORD stride, DWORD colOff, int count, float alphaW,
                        const float* off, float strength, SpLight& L, float countScale = 1.0f)
{
    double sw = 0, sx = 0, sy = 0, sz = 0, sr = 0, sg = 0, sb = 0;
    for (int i = 0; i < count; ++i) {
        const BYTE* p = v + i * stride;
        const float* pos = (const float*)p;
        DWORD c = *(const DWORD*)(p + colOff);     // D3DCOLOR (BGRA in memory)
        float a = ((c >> 24) & 0xFF) / 255.0f;
        float k = alphaW > 0 ? a : 1.0f;
        float r = ((c >> 16) & 0xFF) / 255.0f * k, g = ((c >> 8) & 0xFF) / 255.0f * k, b = (c & 0xFF) / 255.0f * k;
        float lum = 0.3f * r + 0.59f * g + 0.11f * b;
        if (!(lum > 0.002f) || !_finite(pos[0] + pos[1] + pos[2])) continue;
        sw += lum; sx += lum * pos[0]; sy += lum * pos[1]; sz += lum * pos[2];
        sr += r; sg += g; sb += b;
    }
    if (!(sw > 0.01)) return false;
    float c3[3] = { (float)(sx / sw), (float)(sy / sw), (float)(sz / sw) };
    double spread = 0;
    for (int i = 0; i < count; ++i) {
        const float* pos = (const float*)(v + i * stride);
        if (!_finite(pos[0] + pos[1] + pos[2])) continue;
        float dx = pos[0] - c3[0], dy = pos[1] - c3[1], dz = pos[2] - c3[2];
        spread += dx * dx + dy * dy + dz * dz;
    }
    spread = sqrt(spread / count);
    if (!(spread < 60.0)) return false;                  // a sky-wide emitter (weather) is no lamp

    // colour: the particles' hue; brightness grows with how much glows (four
    // vertices a particle, the texture's mean about a quarter of full), easing
    // toward 1 so a big fire is bright but never blinding
    double total = (sr + sg + sb) / 3.0 / 4.0 * 0.5 * countScale;
    float bright = (float)(1.0 - exp(-total * 1.5)) * 1.4f * strength;
    double m = sr > sg ? sr : sg; if (sb > m) m = sb;
    if (!(m > 0) || !(bright > 0.02f)) return false;
    for (int k = 0; k < 3; ++k) L.w[k] = c3[k] + off[k];
    L.col[0] = (float)(sr / m) * bright; L.col[1] = (float)(sg / m) * bright; L.col[2] = (float)(sb / m) * bright;
    float r = (float)spread * 1.5f + 8.0f;      // a bolt at chest height reaches the ground
    L.r = r > 14.0f ? 14.0f : r;

    return true;
}

// One light into this frame's list. Full (a city or an arena: dozens of torch
// flames), the farthest from the camera gives way: first come was the game's
// draw order, which changes as the camera turns, so a vendor's torch near the
// player made the list on some frames and not on others (flickering, owner
// 12-20, Gurubashi Arena: 48 of 48 taken by torches 230 yd off).
static void SpAdd(const SpLight& L, const float* cam)
{
    // emitters of one effect sit together: merge them
    int cur = g_spCur;
    for (int j = 0; j < g_spN[cur]; ++j) {
        SpLight& h = g_sp[cur][j];
        float dx = h.w[0] - L.w[0], dy = h.w[1] - L.w[1], dz = h.w[2] - L.w[2];
        if (dx * dx + dy * dy + dz * dz < 1.5f * 1.5f) {
            for (int k = 0; k < 3; ++k) h.col[k] = h.col[k] + L.col[k] > 1.6f * g_spStrength
                                                   ? 1.6f * g_spStrength : h.col[k] + L.col[k];
            if (L.r > h.r) h.r = L.r;
            ++g_spLit;
            return;
        }
    }
    if (g_spN[cur] >= kSpCap) {
        int drop = -1;
        float farD = -1.0f;
        for (int j = 0; j < g_spN[cur]; ++j) {
            const SpLight& h = g_sp[cur][j];
            float dx = h.w[0] - cam[0], dy = h.w[1] - cam[1], dz = h.w[2] - cam[2];
            float d = dx * dx + dy * dy + dz * dz;
            if (d > farD) { farD = d; drop = j; }
        }
        float dx = L.w[0] - cam[0], dy = L.w[1] - cam[1], dz = L.w[2] - cam[2];
        if (drop < 0 || !(dx * dx + dy * dy + dz * dz < farD)) return;
        g_sp[cur][drop] = L;
        ++g_spLit;
        return;
    }
    g_sp[cur][g_spN[cur]++] = L;
    ++g_spLit;
}

// The lights the pass draws: each frame's list eased in over time. A frame's
// list is rebuilt from scratch from the particles alive in it, so a sparkly
// emitter (glowing shoulders, a weapon enchant) gave a light whose brightness
// and centre jumped every frame: it flickered hard (owner 12-20). A new light
// joins the one it matches (within kSpMatch yd) and the colour eases toward
// the frame's; a light no frame names any more fades out instead of vanishing.
static SpLight   g_spSm[kSpCap];
static int       g_spSmN = 0;
static const float kSpMatch = 2.0f;

// Pure: the offline test calls it. dt in seconds.
static void SpSmooth(const SpLight* raw, int n, float dt, const float* cam)
{
    if (!(dt > 0.0f)) dt = 0.0f;
    if (dt > 0.25f) dt = 0.25f;
    float aPos  = 1.0f - expf(-dt * 20.0f);   // follows a moving caster closely
    float aRise = 1.0f - expf(-dt * 8.0f);    // brightens over ~1/8 s
    float aFall = 1.0f - expf(-dt * 5.0f);    // dims over ~1/5 s
    bool used[kSpCap] = {};
    bool seen[kSpCap] = {};
    // each held light takes the nearest of the frame's within reach
    for (int j = 0; j < g_spSmN; ++j) {
        SpLight& h = g_spSm[j];
        int best = -1;
        float bestD = kSpMatch * kSpMatch;
        for (int i = 0; i < n; ++i) {
            if (used[i]) continue;
            float dx = raw[i].w[0] - h.w[0], dy = raw[i].w[1] - h.w[1], dz = raw[i].w[2] - h.w[2];
            float d = dx * dx + dy * dy + dz * dz;
            if (d < bestD) { bestD = d; best = i; }
        }
        if (best < 0) continue;
        used[best] = seen[j] = true;
        const SpLight& L = raw[best];
        for (int k = 0; k < 3; ++k) {
            h.w[k] += (L.w[k] - h.w[k]) * aPos;
            float a = L.col[k] > h.col[k] ? aRise : aFall;
            h.col[k] += (L.col[k] - h.col[k]) * a;
        }
        h.r += (L.r - h.r) * aRise;
    }
    // the rest fade; gone when too faint to see
    int w = 0;
    for (int j = 0; j < g_spSmN; ++j) {
        SpLight h = g_spSm[j];
        if (!seen[j]) for (int k = 0; k < 3; ++k) h.col[k] -= h.col[k] * aFall;
        float m = h.col[0] > h.col[1] ? h.col[0] : h.col[1];
        if (h.col[2] > m) m = h.col[2];
        if (m > 0.02f) g_spSm[w++] = h;
    }
    g_spSmN = w;
    // the frame's new ones start faint; full, the farthest held one gives way
    for (int i = 0; i < n; ++i) {
        if (used[i]) continue;
        SpLight L = raw[i];
        for (int k = 0; k < 3; ++k) L.col[k] *= aRise;
        if (g_spSmN < kSpCap) { g_spSm[g_spSmN++] = L; continue; }
        int drop = -1;
        float farD = -1.0f;
        for (int j = 0; j < g_spSmN; ++j) {
            float dx = g_spSm[j].w[0] - cam[0], dy = g_spSm[j].w[1] - cam[1], dz = g_spSm[j].w[2] - cam[2];
            float d = dx * dx + dy * dy + dz * dz;
            if (d > farD) { farD = d; drop = j; }
        }
        float dx = L.w[0] - cam[0], dy = L.w[1] - cam[1], dz = L.w[2] - cam[2];
        if (drop >= 0 && dx * dx + dy * dy + dz * dz < farD) g_spSm[drop] = L;
    }
}

// The samples waiting for this draw -> one light per emitter.
static void SpCollect()
{
    // the world camera only (not a portrait or the character preview)
    BYTE* gx = kGxDevice;
    float view[16], proj[16];
    if (!gx || !ReadMatrices(gx, view, proj)) return;
    float p0 = g_spRefP0, p5 = g_spRefP5;
    if (!(fabsf(p0) > 1e-4f) || fabsf(proj[0] - p0) > 0.02f * fabsf(p0) || fabsf(proj[5] - p5) > 0.02f * fabsf(p5)) {
        ++g_spOtherCam;
        return;
    }
    const float off[3] = { 0, 0, 0 };      // the samples are the world's already
    float cam[3] = { 0, 0, 0 };
    if (Finite(kCameraPos, 3)) memcpy(cam, kCameraPos, 12);
    for (int i = 0; i < g_spFillN; ++i) {
        const SpFill& f = g_spFill[i];
        SpLight L;
        // one sample stands for a particle's four vertices, f.n of them for all
        if (!SpLightFrom((const BYTE*)&g_spSamp[f.first], sizeof(SpSample), 12, f.n, g_spAlphaW, off,
                         g_spStrength, L, 4.0f * f.particles / f.n)) continue;
        float before = L.col[0] > L.col[1] ? L.col[0] : L.col[1];
        if (L.col[2] > before) before = L.col[2];
        float after = 0;
        for (int k = 0; k < 3; ++k) { L.col[k] *= g_spHue[k]; if (L.col[k] > after) after = L.col[k]; }
        if (!(after > 0)) continue;
        for (int k = 0; k < 3; ++k) L.col[k] *= before / after;
        if (g_spSaid < 8) {
            ++g_spSaid;
            float dx = L.w[0] - cam[0], dy = L.w[1] - cam[1], dz = L.w[2] - cam[2];
            Log("spell light: %d particles, %.1f yd from the camera, colour %.2f %.2f %.2f, reach %.1f yd",
                f.particles, sqrtf(dx * dx + dy * dy + dz * dz), L.col[0], L.col[1], L.col[2], L.r);
        }
        SpAdd(L, cam);
    }
}

// Reads up to 16 of the particles just written (the first and middle corner of each).
static void SpSampleFill(const BYTE* pos, const BYTE* colour, DWORD posStride, DWORD colStride,
                         int verts, int perParticle)
{
    if (perParticle < 1 || perParticle > 16 || verts < perParticle || !pos || !colour) return;
    if (g_spFillN >= 64 || posStride < 12 || posStride > 64 || colStride < 4 || colStride > 64) return;
    int particles = verts / perParticle;
    int n = particles < 16 ? particles : 16;
    if (g_spSampN + n > 1024) return;
    float v2w[16], proj[16];
    if (!CamNow(v2w, proj)) return;
    for (int i = 0; i < n; ++i) {
        int v = (int)((long long)i * particles / n) * perParticle;
        const float* a = (const float*)(pos + v * posStride);
        const float* b = (const float*)(pos + (v + perParticle / 2) * posStride);
        SpSample& s = g_spSamp[g_spSampN + i];
        float e[3];
        for (int k = 0; k < 3; ++k) e[k] = 0.5f * (a[k] + b[k]);
        for (int k = 0; k < 3; ++k) s.p[k] = e[0] * v2w[k] + e[1] * v2w[4 + k] + e[2] * v2w[8 + k] + v2w[12 + k];
        s.c = *(const DWORD*)(colour + v * colStride);
    }
    SpFill& f = g_spFill[g_spFillN++];
    f.first = g_spSampN; f.n = n; f.particles = particles;
    g_spSampN += n;
    ++g_spFills;
}

static int __fastcall EmitterFillHook(void* self, void* /*edx*/, DWORD* desc, void* a2, void* a3)
{
    bool want = g_spOk && g_spOn && g_plOn && g_active && !g_failed && !g_lightSpace && desc;
    const BYTE* pos = NULL;
    const BYTE* colour = NULL;
    if (want) { pos = (const BYTE*)desc[0]; colour = (const BYTE*)desc[2]; }
    int r = ((EmitterFill_t)kEmitterFill)(self, desc, a2, a3);
    if (!want) return r;
    __try {
        SpSampleFill(pos, colour, desc[4], desc[6], (int)desc[8], *(const int*)((const BYTE*)self + 0x8c));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_spOk = false;
        Log("fault 0x%08lX reading particles: spell lights off for this session", GetExceptionCode());
    }
    return r;
}

static void __fastcall EmitterDrawHook(void* self, void* /*edx*/, const void* verts, int fmt, int count, int indices)
{
    bool want = g_spOk && g_spOn && g_plOn && g_active && !g_failed && !g_lightSpace && g_spIn == 0;
    if (want) { ++g_spIn; g_spAdd = false; }
    ((EmitterDraw_t)kEmitterDraw)(self, verts, fmt, count, indices);
    if (!want) return;
    --g_spIn;
    ++g_spEmitters;
    if (g_spAdd) {
        __try {
            SpCollect();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            g_spOk = false;
            Log("fault 0x%08lX making spell lights: off for this session", GetExceptionCode());
        }
    }
    g_spFillN = g_spSampN = 0;         // drawn: nothing waits
}

#include "framecheck.inl"

static HRESULT __stdcall PresentHook(IDirect3DDevice9* d, const RECT* a, const RECT* b, HWND w, const RGNDATA* r)
{
    FrameCheck_Present(d);
    HRESULT hr = g_realPresent(d, a, b, w, r);
    RecheckDeviceHooks(d, "Present");
    g_spCur ^= 1;                      // spell lights: this frame's become the next pass's
    g_spN[g_spCur] = 0;
    {
        static LARGE_INTEGER s_last = {};
        LARGE_INTEGER now, freq;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&freq);
        float dt = s_last.QuadPart ? (float)((double)(now.QuadPart - s_last.QuadPart) / (double)freq.QuadPart) : 0.0f;
        s_last = now;
        float cam[3] = { 0, 0, 0 };
        if (Readable(kCameraPos, 12) && Finite(kCameraPos, 3)) memcpy(cam, kCameraPos, 12);   // (the offline test has no client)
        if (g_spOn && g_spOk) SpSmooth(g_sp[g_spCur ^ 1], g_spN[g_spCur ^ 1], dt, cam);
        else g_spSmN = 0;
    }
    g_spFillN = g_spSampN = 0;
    // a recording the game's shadow scene started this frame (it ran after our
    // pass) is kept: the frame it belongs to is the next one
    __try {
        if (!(g_lsOwnArm && g_capturing)) ArmCapture(d);
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_capturing = false; }
    g_lsOwnArm = false;
    return hr;
}

static HRESULT __stdcall SetDSHook(IDirect3DDevice9* d, IDirect3DSurface9* s)
{
    if (g_ownHold && s == g_smSurf) return D3D_OK;
    if (!g_ownOn && !g_inPass && s && s == g_smSurf && g_depthSurf) {
        // the game binding our shadow atlas as its depth: it read it back while
        // one of our sections had it bound (gx keeps a saved depth pointer, 0x68E510)
        if (!g_saidAtlasAsDepth)
            Log("the game bound the shadow atlas as its depth buffer: the world's depth is put back instead");
        g_saidAtlasAsDepth = true;
        s = g_depthSurf;
    }
    // gx putting back a depth it saved before the last Reset: that surface is freed
    if (s && s == g_deadDepth && g_depthSurf && s != g_depthSurf && _ReturnAddress() == kGxRestoreDepthRet) {
        if (!g_saidDeadDepth)
            Log("gx put back the depth buffer it saved before the Reset (%p, freed): ours (%p) is bound instead",
                (void*)s, (void*)g_depthSurf);
        g_saidDeadDepth = true;
        s = g_depthSurf;
    }
    // (render scale's stand-in for the depth counts as the client's own)
    g_curDepth = RenderScale_ClientDepth(s);
    g_curDepthFrom = _ReturnAddress();
    if (g_ownHold && s != g_smSurf) {       // ours read back and set again is not the game's
        if (s) s->AddRef();
        if (g_game.ds) g_game.ds->Release();
        g_game.ds = s;
        return D3D_OK;
    }
    return g_realSetDS(d, s);
}

// While one of our sections has the atlas bound, the game reading the device
// back gets its own target and depth, never ours: gx keeps what it reads (the
// saved depth at 0x68E510, put back by 0x68E540) and would bind our atlas, or
// after a Reset a freed one, as the world's depth buffer.
static HRESULT __stdcall GetDSHook(IDirect3DDevice9* d, IDirect3DSurface9** out)
{
    if (g_ownOn && out) {
        *out = g_game.ds;
        if (!g_game.ds) return D3DERR_NOTFOUND;
        g_game.ds->AddRef();
        return D3D_OK;
    }
    return g_realGetDS(d, out);
}

static HRESULT __stdcall GetRTHook(IDirect3DDevice9* d, DWORD index, IDirect3DSurface9** out)
{
    if (g_ownOn && index == 0 && out && g_game.rt) {
        *out = g_game.rt;
        g_game.rt->AddRef();
        return D3D_OK;
    }
    return g_realGetRT(d, index, out);
}

static HRESULT __stdcall SetRTHook(IDirect3DDevice9* d, DWORD index, IDirect3DSurface9* s)
{
    if (g_ownHold && index == 0 && s == g_smColor) return D3D_OK;
    if (g_ownHold && index == 0 && s && s != g_smColor) {
        s->AddRef();
        if (g_game.rt) g_game.rt->Release();
        g_game.rt = s;
        D3DSURFACE_DESC desc = {};
        s->GetDesc(&desc);
        D3DVIEWPORT9 vp = { 0, 0, desc.Width, desc.Height, 0.0f, 1.0f };   // as D3D does on a target change
        g_game.vp = vp;
        return D3D_OK;
    }
    return g_realSetRT(d, index, s);
}

static HRESULT __stdcall SetVPHook(IDirect3DDevice9* d, const D3DVIEWPORT9* vp)
{
    if (g_ownHold && vp) { g_game.vp = *vp; return D3D_OK; }
    return g_realSetVP(d, vp);
}

static HRESULT __stdcall SetRSHook(IDirect3DDevice9* d, D3DRENDERSTATETYPE st, DWORD v)
{
    if (g_ownHold) {
        int i = OwnRSIndex(st);
        if (i >= 0) { g_game.rs[i] = v; return D3D_OK; }
    }
    return g_realSetRS(d, st, v);
}

static HRESULT __stdcall SetPSHook(IDirect3DDevice9* d, IDirect3DPixelShader9* ps)
{
    if (g_ownHold && (ps == g_psSmSolid || ps == g_psSmAlpha)) return D3D_OK;
    if (g_ownHold && ps != g_psSmSolid && ps != g_psSmAlpha) {
        if (ps) ps->AddRef();
        if (g_game.ps) g_game.ps->Release();
        g_game.ps = ps;
        return D3D_OK;
    }
    return g_realSetPS(d, ps);
}

// water.cpp's per-draw hooks, registered by Water_Install (none: stock liquid)
static WaterHooks g_water = {};
void Lighting_SetWaterHooks(const WaterHooks& h) { g_water = h; }

// Ground clutter drawn ahead of our passes (ClutterThunk below): its draws are
// not shadow casters or G-buffer draws. The first few say how the client draws it.
static bool g_inClutter = false;
static int  g_clutterProbe = 4;
static void ClutterProbe(IDirect3DDevice9* d)
{
    --g_clutterProbe;
    DWORD z = 0, zw = 0, ab = 0, at = 0, ar = 0;
    d->GetRenderState(D3DRS_ZENABLE, &z);
    d->GetRenderState(D3DRS_ZWRITEENABLE, &zw);
    d->GetRenderState(D3DRS_ALPHABLENDENABLE, &ab);
    d->GetRenderState(D3DRS_ALPHATESTENABLE, &at);
    d->GetRenderState(D3DRS_ALPHAREF, &ar);
    Log("ground clutter draw: z %lu, z write %lu, alpha blend %lu, alpha test %lu (ref %lu)", z, zw, ab, at, ar);
}

static HRESULT __stdcall DrawPrimHook(IDirect3DDevice9* d, D3DPRIMITIVETYPE p, UINT start, UINT count)
{
    if (g_spIn) SpNoteBlend(d);       // inside a particle emitter's draw: additive?
    if (Atmosphere_BeforeDraw(d)) {    // a particle / ribbon draw, softened (atmosphere.cpp)
        HRESULT hr = g_realDrawPrim(d, p, start, count);
        Atmosphere_AfterDraw(d);
        return hr;
    }
    if (g_lightSpace) {                // the game's shadow scene: recorded, not drawn
        CaptureLightDraw(d, false, p, 0, 0, 0, start, count);
        return D3D_OK;
    }
    if (g_inClutter && g_clutterProbe > 0) ClutterProbe(d);
    if (g_capturing && !g_inPass && !g_inClutter)
        CaptureDraw(d, false, p, 0, 0, 0, start, count);
    if (g_water.armed && g_water.armed() && g_water.before(d)) {     // a liquid draw (water.cpp)
        HRESULT hr = g_realDrawPrim(d, p, start, count);
        g_water.after(d, false, p, 0, 0, 0, start, count);
        return hr;
    }
    if (!g_ownOn && !g_inPass && !g_inClutter && NormalMaps_BeforeDraw(d)) {     // an opaque world draw + G-buffer (normalmaps.cpp)
        HRESULT hr = g_realDrawPrim(d, p, start, count);
        NormalMaps_AfterDraw(d);
        return hr;
    }
    return g_realDrawPrim(d, p, start, count);
}

static HRESULT __stdcall DrawIdxHook(IDirect3DDevice9* d, D3DPRIMITIVETYPE p, INT base, UINT minIndex,
                                     UINT numVerts, UINT start, UINT count)
{
    if (g_spIn) SpNoteBlend(d);
    if (Atmosphere_BeforeDraw(d)) {
        HRESULT hr = g_realDrawIdx(d, p, base, minIndex, numVerts, start, count);
        Atmosphere_AfterDraw(d);
        return hr;
    }
    if (g_lightSpace) {
        CaptureLightDraw(d, true, p, base, minIndex, numVerts, start, count);
        return D3D_OK;
    }
    if (g_inClutter && g_clutterProbe > 0) ClutterProbe(d);
    if (g_capturing && !g_inPass && !g_inClutter)
        CaptureDraw(d, true, p, base, minIndex, numVerts, start, count);
    if (g_water.armed && g_water.armed() && g_water.before(d)) {
        HRESULT hr = g_realDrawIdx(d, p, base, minIndex, numVerts, start, count);
        g_water.after(d, true, p, base, minIndex, numVerts, start, count);
        return hr;
    }
    if (!g_ownOn && !g_inPass && !g_inClutter && NormalMaps_BeforeDraw(d)) {
        HRESULT hr = g_realDrawIdx(d, p, base, minIndex, numVerts, start, count);
        NormalMaps_AfterDraw(d);
        return hr;
    }
    return g_realDrawIdx(d, p, base, minIndex, numVerts, start, count);
}

static HRESULT __stdcall CreateVSHook(IDirect3DDevice9* d, const DWORD* code, IDirect3DVertexShader9** out)
{
    HRESULT hr = g_realCreateVS(d, code, out);
    if (SUCCEEDED(hr) && out && *out) {
        BYTE layout = kLayoutNone;
        __try { layout = ClassifyVs(code); } __except (EXCEPTION_EXECUTE_HANDLER) { layout = kLayoutNone; }
        VsSlot* s = VsFind(*out, true);
        if (s) s->layout = layout;
        ++g_vsClassified[layout];
    }
    return hr;
}

static HRESULT __stdcall SetVSHook(IDirect3DDevice9* d, IDirect3DVertexShader9* vs)
{
    g_curVs = vs;
    VsSlot* s = vs ? VsFind(vs, false) : NULL;
    g_curLayout = s ? s->layout : kLayoutNone;
    return g_realSetVS(d, vs);
}

static HRESULT __stdcall SetConstFHook(IDirect3DDevice9* d, UINT start, const float* p, UINT count)
{
    if (g_capturing && !g_inPass && p && start < 256) {
        UINT n = start + count > 256 ? 256 - start : count;
        memcpy(g_capRunF[start], p, n * 16);
        CapConst(kRecF, start, p, n, 16);
    }
    return g_realSetConstF(d, start, p, count);
}

static HRESULT __stdcall SetConstIHook(IDirect3DDevice9* d, UINT start, const int* p, UINT count)
{
    if (g_capturing && !g_inPass && p && start < 16)
        CapConst(kRecI, start, p, start + count > 16 ? 16 - start : count, 16);
    return g_realSetConstI(d, start, p, count);
}

static HRESULT __stdcall SetConstBHook(IDirect3DDevice9* d, UINT start, const BOOL* p, UINT count)
{
    if (g_capturing && !g_inPass && p && start < 16)
        CapConst(kRecB, start, p, start + count > 16 ? 16 - start : count, 4);
    return g_realSetConstB(d, start, p, count);
}

static bool HookSlot(void** vt, int i, void* hook, void** orig)
{
    if (vt[i] == hook) return *orig != NULL;
    DWORD old = 0;
    if (!VirtualProtect(&vt[i], sizeof(void*), PAGE_EXECUTE_READWRITE, &old))
        return false;
    *orig = vt[i];
    vt[i] = hook;
    VirtualProtect(&vt[i], sizeof(void*), old, &old);
    return true;
}

// The device's methods the recording needs. Before the client creates any
// shader (CreateDevice), so every one is classified.
struct DevHook { int slot; void* hook; void** real; const char* name; };
static const DevHook kDevHooks[] = {
    { kVtPresent,         (void*)&PresentHook,   (void**)&g_realPresent,   "Present" },
    { kVtSetDepthStencil, (void*)&SetDSHook,     (void**)&g_realSetDS,     "SetDepthStencilSurface" },
    { kVtDrawPrimitive,   (void*)&DrawPrimHook,  (void**)&g_realDrawPrim,  "DrawPrimitive" },
    { kVtDrawIndexed,     (void*)&DrawIdxHook,   (void**)&g_realDrawIdx,   "DrawIndexedPrimitive" },
    { kVtCreateVS,        (void*)&CreateVSHook,  (void**)&g_realCreateVS,  "CreateVertexShader" },
    { kVtSetVS,           (void*)&SetVSHook,     (void**)&g_realSetVS,     "SetVertexShader" },
    { kVtSetVSConstF,     (void*)&SetConstFHook, (void**)&g_realSetConstF, "SetVertexShaderConstantF" },
    { kVtSetVSConstI,     (void*)&SetConstIHook, (void**)&g_realSetConstI, "SetVertexShaderConstantI" },
    { kVtSetVSConstB,     (void*)&SetConstBHook, (void**)&g_realSetConstB, "SetVertexShaderConstantB" },
    { kVtSetRenderTarget, (void*)&SetRTHook,     (void**)&g_realSetRT,     "SetRenderTarget" },
    { kVtSetViewport,     (void*)&SetVPHook,     (void**)&g_realSetVP,     "SetViewport" },
    { kVtSetRenderState,  (void*)&SetRSHook,     (void**)&g_realSetRS,     "SetRenderState" },
    { kVtSetPixelShader,  (void*)&SetPSHook,     (void**)&g_realSetPS,     "SetPixelShader" },
    { kVtGetDepthStencil, (void*)&GetDSHook,     (void**)&g_realGetDS,     "GetDepthStencilSurface" },
    { kVtGetRenderTarget, (void*)&GetRTHook,     (void**)&g_realGetRT,     "GetRenderTarget" },
};

static void HookShadowDevice(IDirect3DDevice9* dev)
{
    void** vt = *(void***)dev;
    g_smHooked = true;
    for (size_t i = 0; i < sizeof(kDevHooks) / sizeof(kDevHooks[0]) && g_smHooked; ++i)
        g_smHooked = HookSlot(vt, kDevHooks[i].slot, kDevHooks[i].hook, kDevHooks[i].real);
    if (!g_smHooked)
        Log("could not hook the device for the shadow map: the client's own shadows stay");
}

// Is p inside the module that holds `in` (its image)?
static bool InModuleOf(const void* p, const void* in)
{
    HMODULE m = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)in, &m) || !m)
        return false;
    const BYTE* b = (const BYTE*)m;
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(b + ((const IMAGE_DOS_HEADER*)b)->e_lfanew);
    return (const BYTE*)p >= b && (const BYTE*)p < b + nt->OptionalHeader.SizeOfImage;
}

// D3D9 rewrites some of the device's methods in its table on Reset (seen: the
// vertex shader constant setter, 12-20): our hook there is gone, the recording
// stops seeing the game's constants and every shadow draw is refused (the
// see-through world after changing a Video setting). Put back any of ours that
// the runtime itself replaced: only a slot that now points into the same
// module as the function we chain to (d3d9.dll). Anything else there (another
// of our modules, an overlay) chains over ours and is left alone: hooking over
// it would call ourselves in a loop.
static void RecheckDeviceHooks(IDirect3DDevice9* dev, const char* when)
{
    if (!dev || !g_smHooked) return;
    void** vt = *(void***)dev;
    for (size_t i = 0; i < sizeof(kDevHooks) / sizeof(kDevHooks[0]); ++i) {
        const DevHook& h = kDevHooks[i];
        void* now = vt[h.slot];
        void* was = *h.real;
        if (now == h.hook || !was) continue;
        // the runtime's own function back in the slot, or another of the runtime's
        // (when we chain straight to the runtime, not to another hook of this DLL)
        bool runtime = now == was || (InModuleOf(now, was) && !InModuleOf(was, (const void*)&InModuleOf));
        if (!runtime) continue;
        if (HookSlot(vt, h.slot, h.hook, h.real))
            Log("%s: the device's %s (slot %d) no longer went through us (the runtime put %p there, we chained to "
                "%p): hooked again", when, h.name, h.slot, now, was);
        else {
            Log("%s: could not hook %s (slot %d) again: shadow map off", when, h.name, h.slot);
            g_smHooked = false;
            return;
        }
    }
}

// The device's constants against the ones we tracked: a difference means an
// upload got past our hooks. The device wins: the tracked copy and the
// recording take its values, and the hooks are checked again. Returns true
// when they had differed.
static bool SyncTrackedConsts(IDirect3DDevice9* d, UINT reg, UINT count)
{
    float dev4[8][4];
    if (count > 8 || reg + count > 256 || FAILED(d->GetVertexShaderConstantF(reg, &dev4[0][0], count)))
        return false;
    if (memcmp(dev4, g_capRunF[reg], count * 16) == 0)
        return false;
    static DWORD s_said = 0;
    if (s_said < 8) {
        ++s_said;
        Log("tracked c%u..c%u differed from the device's (tracked %.5f %.5f %.5f %.5f, device %.5f %.5f %.5f %.5f): "
            "taking the device's", reg, reg + count - 1, g_capRunF[reg][0], g_capRunF[reg][1], g_capRunF[reg][2],
            g_capRunF[reg][3], dev4[0][0], dev4[0][1], dev4[0][2], dev4[0][3]);
    }
    memcpy(g_capRunF[reg], dev4, count * 16);
    if (g_capturing) CapConst(kRecF, reg, dev4, count, 16);
    RecheckDeviceHooks(d, "constants check");
    return true;
}

// --- the light: cascades fitted to the view, snapped to the texel grid
struct Cascade {
    float m[16];            // view -> light clip (row vectors; x, y -1..1, z 0..1)
    double w[16];           // world -> light clip (the game's shadow scene draws in world terms)
    float rowU[4], rowV[4], rowD[4];   // view -> atlas texel u, v and depth
    float texelYards, biasDepth, radius;
    float depthPerYard;
    float centerW[3];       // the sphere's centre in the world
};

// Last frame's cascades: what the game's shadow scene is asked to cull for (it
// runs before the frame's camera is final).
static bool  g_prevCasOk = false;
static int   g_prevCasCount = 0;
static float g_prevCenter[2][3], g_prevRad[2], g_prevCam[3], g_prevTravel[3];
static int   g_lastOutdoor = -1;
// the game's light colours around the shadow scene call (this frame) and as the
// pass read them (last frame), to find the frame the whole scene dims
static DWORD g_colSun[3][2];            // before 0x7BB570, after it, after LightWindow
static bool  g_colSunSeen = false;
static DWORD g_prevAmbC = 0, g_prevDirC = 0;
static float g_prevShadowW = -1, g_prevSunV[3];

// One cascade around the frustum's slice zn..zf, seen along the light's axes
// (right, up, forward): view -> clip (m), world -> clip (w), its sphere.
static void FitCascade(const float* vw, const float* p, const double axes[3][3], double zn, double zf, int size,
                       double reach, Cascade& k)
{
    // view -> light coordinate along each axis: v . A[k] + T[k]
    double A[3][3], T[3];
    for (int a = 0; a < 3; ++a) {
        for (int j = 0; j < 3; ++j)
            A[a][j] = vw[j * 4 + 0] * axes[a][0] + vw[j * 4 + 1] * axes[a][1] + vw[j * 4 + 2] * axes[a][2];
        T[a] = vw[12] * axes[a][0] + vw[13] * axes[a][1] + vw[14] * axes[a][2];
    }
    double corner[8][3], ctr[3] = { 0, 0, 0 };
    for (int i = 0; i < 8; ++i) {
        double zz = (i & 4) ? zf : zn, sx = (i & 1) ? 1 : -1, sy = (i & 2) ? 1 : -1;
        corner[i][0] = (sx - p[8]) / p[0] * zz;
        corner[i][1] = (sy - p[9]) / p[5] * zz;
        corner[i][2] = zz;
        for (int a = 0; a < 3; ++a) ctr[a] += corner[i][a] / 8;
    }
    double rad = 0;
    for (int i = 0; i < 8; ++i) {
        double dx = corner[i][0] - ctr[0], dy = corner[i][1] - ctr[1], dz = corner[i][2] - ctr[2];
        double dd = sqrt(dx * dx + dy * dy + dz * dz);
        if (dd > rad) rad = dd;
    }
    rad = ceil(rad * 2) / 2;                          // steady while the camera only turns
    double lc[3];
    for (int a = 0; a < 3; ++a)
        lc[a] = ctr[0] * A[a][0] + ctr[1] * A[a][1] + ctr[2] * A[a][2] + T[a];
    double texel = 2 * rad / size;
    lc[0] = floor(lc[0] / texel) * texel;             // whole texels in a world-fixed frame:
    lc[1] = floor(lc[1] / texel) * texel;             // edges do not crawl as the camera moves
    double zmin = lc[2] - rad - reach, zr = 2 * rad + reach;
    float* m = k.m;
    for (int j = 0; j < 3; ++j) {
        m[j * 4 + 0] = (float)(A[0][j] / rad);
        m[j * 4 + 1] = (float)(A[1][j] / rad);
        m[j * 4 + 2] = (float)(A[2][j] / zr);
        m[j * 4 + 3] = 0;
    }
    m[12] = (float)((T[0] - lc[0]) / rad);
    m[13] = (float)((T[1] - lc[1]) / rad);
    m[14] = (float)((T[2] - zmin) / zr);
    m[15] = 1;
    double* w = k.w;
    for (int j = 0; j < 3; ++j) {
        w[j * 4 + 0] = axes[0][j] / rad;
        w[j * 4 + 1] = axes[1][j] / rad;
        w[j * 4 + 2] = axes[2][j] / zr;
        w[j * 4 + 3] = 0;
    }
    w[12] = -lc[0] / rad;
    w[13] = -lc[1] / rad;
    w[14] = -zmin / zr;
    w[15] = 1;
    for (int a = 0; a < 3; ++a)
        k.centerW[a] = (float)(ctr[0] * vw[0 * 4 + a] + ctr[1] * vw[1 * 4 + a] + ctr[2] * vw[2 * 4 + a] + vw[12 + a]);
    k.texelYards = (float)texel;
    k.radius = (float)rad;
    k.depthPerYard = (float)(1.0 / zr);
}

static bool BuildCascades(const FrameInputs& in, Cascade* cas, int count, float& split, float& distance)
{
    distance = g_smDistance < in.farLimit ? g_smDistance : in.farLimit;
    split = count > 1 ? (g_smSplit < distance * 0.5f ? g_smSplit : distance * 0.5f) : distance;
    double f[3] = { -in.sunW[0], -in.sunW[1], -in.sunW[2] };     // the way the light travels
    double fl = sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (!(fl > 1e-4)) return false;
    for (int i = 0; i < 3; ++i) f[i] /= fl;
    double up[3] = { 0, 0, 1 };
    if (fabs(f[2]) > 0.99) { up[0] = 1; up[2] = 0; }
    double r[3] = { f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0] };
    double rl = sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    for (int i = 0; i < 3; ++i) r[i] /= rl;
    double u[3] = { r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0] };
    for (int c = 0; c < count; ++c) {
        double zn = c == 0 ? 0.25 : split, zf = (c == 0 && count > 1) ? split : distance;
        const double axes[3][3] = { { r[0], r[1], r[2] }, { u[0], u[1], u[2] }, { f[0], f[1], f[2] } };
        FitCascade(in.viewToWorld, in.proj, axes, zn, zf, g_smSize, g_smReach, cas[c]);
        double hs = 0.5 * g_smSize, lo = (double)c * g_smSize;
        const float* m = cas[c].m;
        for (int j = 0; j < 4; ++j) {
            cas[c].rowU[j] = (float)(m[j * 4 + 0] * hs + (j == 3 ? hs + lo : 0));
            cas[c].rowV[j] = (float)(-m[j * 4 + 1] * hs + (j == 3 ? hs : 0));
            cas[c].rowD[j] = m[j * 4 + 2];
        }
        cas[c].biasDepth = (float)(g_smBias * cas[c].depthPerYard);
    }
    return true;
}

// The first recorded draw's projection, per layout, against the client's own:
// the same up to the sign of each view axis (S), or that layout is not replayed.
static bool ProjectionSigns(int layout, const float* proj, float s[3])
{
    const float (*c)[4] = g_capProj[layout];
    float U[4][4];
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
            U[row][col] = layout == kLayoutT ? c[col][row] : c[row][col];
    bool ok = fabsf(fabsf(U[0][0]) - fabsf(proj[0])) <= 0.05f * fabsf(proj[0]) &&
              fabsf(fabsf(U[1][1]) - fabsf(proj[5])) <= 0.05f * fabsf(proj[5]) &&
              fabsf(fabsf(U[2][3]) - 1.0f) < 0.01f && fabsf(U[3][3]) < 0.01f &&
              fabsf(U[0][1]) < 0.02f && fabsf(U[1][0]) < 0.02f && fabsf(U[0][3]) < 0.01f &&
              fabsf(U[1][3]) < 0.01f;
    if (!ok) {
        if (!g_saidLayoutBad[layout])
            Log("shadow map: the %s projection is not the client's (%.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f / "
                "%.3f %.3f %.3f %.3f / %.3f %.3f %.3f %.3f vs p0 %.3f p5 %.3f); those draws cast nothing",
                layout == kLayoutT ? "model/building" : "terrain", U[0][0], U[0][1], U[0][2], U[0][3], U[1][0],
                U[1][1], U[1][2], U[1][3], U[2][0], U[2][1], U[2][2], U[2][3], U[3][0], U[3][1], U[3][2],
                U[3][3], proj[0], proj[5]);
        g_saidLayoutBad[layout] = true;
        return false;
    }
    s[0] = (U[0][0] < 0) == (proj[0] < 0) ? 1.0f : -1.0f;
    s[1] = (U[1][1] < 0) == (proj[5] < 0) ? 1.0f : -1.0f;
    s[2] = U[2][3] > 0 ? 1.0f : -1.0f;
    return true;
}

static bool EnsureShadowMap(IDirect3DDevice9* dev, UINT w, UINT h)
{
    if (!g_psSmSolid && FAILED(dev->CreatePixelShader((const DWORD*)kLightingShadowSolid, &g_psSmSolid)))
        return false;
    if (!g_psSmAlpha && FAILED(dev->CreatePixelShader((const DWORD*)kLightingShadowAlpha, &g_psSmAlpha)))
        return false;
    if (g_smTex && (g_smW != w || g_smH != h)) {
        RELEASE(g_smSurf); RELEASE(g_smTex); RELEASE(g_smColor);
    }
    if (g_smTex)
        return true;
    if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &g_smTex, NULL)) ||
        FAILED(g_smTex->GetSurfaceLevel(0, &g_smSurf)) ||
        (FAILED(dev->CreateRenderTarget(w, h, (D3DFORMAT)MAKEFOURCC('N', 'U', 'L', 'L'), D3DMULTISAMPLE_NONE, 0,
                                        FALSE, &g_smColor, NULL)) &&
         FAILED(dev->CreateRenderTarget(w, h, D3DFMT_R5G6B5, D3DMULTISAMPLE_NONE, 0, FALSE, &g_smColor, NULL)))) {
        RELEASE(g_smSurf); RELEASE(g_smTex); RELEASE(g_smColor);
        Log("shadow map: could not create the %ux%u atlas", w, h);
        if (g_smSize > 2048) {
            g_smSize = 2048;
            Log("shadow map: cascades of 2048 from here on");
        }
        return false;
    }
    g_smW = w;
    g_smH = h;
    Log("shadow map: %ux%u INTZ atlas (%d cascade%s of %d)", w, h, g_smCascades, g_smCascades > 1 ? "s" : "",
        g_smSize);
    return true;
}

static DWORD F2D(float f) { DWORD d; memcpy(&d, &f, 4); return d; }

// Replays the recording into the atlas. The caller has captured the state block
// and restores the render target, depth and everything else afterwards.
static unsigned g_lastReplayDraws = 0;
static bool g_lastLive = false;          // the last pass looked up a map drawn as the game drew
static unsigned g_lastLiveTerrain = 0;
static bool RenderShadowMap(IDirect3DDevice9* dev, const FrameInputs& in, const Cascade* cas, int count)
{
    g_lastReplayDraws = 0;
    g_dynSkipped = 0;
    float sign[3][3] = {};
    bool layoutOk[3] = { false, false, false };
    for (int L = 1; L <= 2; ++L)
        if (g_capProjSeen[L] && !g_layoutBad[L]) {
            layoutOk[L] = ProjectionSigns(L, in.proj, sign[L]);
            if (!layoutOk[L]) g_layoutBad[L] = true;
        }
    bool light = LightCastersCover();
    if (!layoutOk[1] && !layoutOk[2] && !light)
        return false;
    // the game's shadow scene, cascade c: its view -> world -> this cascade's light clip
    float lightRegs[2][4][4] = {};
    bool lightOk[2] = { false, false };
    for (int c = 0; c < count && light; ++c) {
        const LightSpace& s = g_ls[c];
        if (!s.ok) continue;
        double lm[16];
        for (int i = 0; i < 4; ++i)
            for (int k = 0; k < 4; ++k) {
                double v = 0;
                for (int j = 0; j < 4; ++j) v += (double)s.toWorld[i * 4 + j] * cas[c].w[j * 4 + k];
                lm[i * 4 + k] = v;
            }
        for (int i = 0; i < 4; ++i)
            for (int k = 0; k < 4; ++k) lightRegs[c][i][k] = (float)lm[k * 4 + i];   // T: columns
        lightOk[c] = true;
    }
    if (!EnsureShadowMap(dev, (UINT)(g_smSize * count), (UINT)g_smSize))
        return false;

    // the per-layout projection registers for each cascade: S . M
    float regs[2][3][4][4];
    for (int c = 0; c < count; ++c)
        for (int L = 1; L <= 2; ++L) {
            float sm[16];
            for (int j = 0; j < 4; ++j)
                for (int k = 0; k < 4; ++k)
                    sm[j * 4 + k] = cas[c].m[j * 4 + k] * (j < 3 ? sign[L][j] : 1.0f);
            for (int i = 0; i < 4; ++i)
                for (int k = 0; k < 4; ++k)
                    regs[c][L][i][k] = L == kLayoutT ? sm[k * 4 + i] : sm[i * 4 + k];   // T: columns, R: rows
        }

    dev->SetRenderTarget(0, g_smColor);
    dev->SetDepthStencilSurface(g_smSurf);
    D3DVIEWPORT9 full = { 0, 0, g_smW, g_smH, 0.0f, 1.0f };
    dev->SetViewport(&full);
    dev->Clear(0, NULL, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_DEPTHBIAS, F2D(0.0f));
    dev->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, F2D(g_smSlopeBias));
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    for (UINT s = 0; s < 4; ++s)
        dev->SetStreamSourceFreq(s, 1);

    static float cur[256][4];
    for (int c = 0; c < count; ++c) {
        D3DVIEWPORT9 cv = { (DWORD)(c * g_smSize), 0, (DWORD)g_smSize, (DWORD)g_smSize, 0.0f, 1.0f };
        dev->SetViewport(&cv);
        memcpy(cur, g_capInitF, sizeof(cur));
        g_realSetConstF(dev, 0, &g_capInitF[0][0], 256);
        g_realSetConstI(dev, 0, &g_capInitI[0][0], 16);
        g_realSetConstB(dev, 0, g_capInitB, 16);
        IDirect3DPixelShader9* ps = NULL;
        size_t pos = 0;
        while (pos + sizeof(RecHead) <= g_capLen) {
            const RecHead* h = (const RecHead*)(g_cap + pos);
            pos += sizeof(RecHead);
            if (h->type == kRecF) {
                memcpy(cur[h->start], g_cap + pos, (size_t)h->count * 16);
                g_realSetConstF(dev, h->start, (const float*)(g_cap + pos), h->count);
                pos += (size_t)h->count * 16;
            } else if (h->type == kRecI) {
                g_realSetConstI(dev, h->start, (const int*)(g_cap + pos), h->count);
                pos += (size_t)h->count * 16;
            } else if (h->type == kRecB) {
                g_realSetConstB(dev, h->start, (const BOOL*)(g_cap + pos), h->count);
                pos += (size_t)h->count * 4;
            } else {
                const DrawRec& r = *(const DrawRec*)(g_cap + pos);
                pos += sizeof(DrawRec);
                if (r.dyn && !g_smDynamic) { if (c == 0) ++g_dynSkipped; continue; }
                const float* projRegs;
                if (r.space) {
                    if (r.space != c + 1 || !lightOk[c]) continue;
                    projRegs = &lightRegs[c][0][0];
                } else {
                    if (!layoutOk[r.layout] || (light && r.layout == kLayoutT)) continue;
                    projRegs = &regs[c][r.layout][0][0];
                }
                g_realSetVS(dev, r.vs);
                dev->SetVertexDeclaration(r.decl);
                for (UINT s = 0; s < 4; ++s)
                    dev->SetStreamSource(s, r.vb[s], r.offset[s], r.stride[s]);
                if (r.indexed) dev->SetIndices(r.ib);
                g_realSetConstF(dev, 2, cur[2], 6);   // what the other layout's matrix overwrote
                g_realSetConstF(dev, kLayoutBase[r.layout], projRegs, 4);
                IDirect3DPixelShader9* want = r.tex ? g_psSmAlpha : g_psSmSolid;
                if (want != ps) { dev->SetPixelShader(want); ps = want; }
                if (r.tex) {
                    float ref[4] = { r.alphaRef / 255.0f, 0, 0, 0 };
                    dev->SetPixelShaderConstantF(0, ref, 1);
                    dev->SetTexture(0, r.tex);
                }
                if (r.indexed)
                    g_realDrawIdx(dev, (D3DPRIMITIVETYPE)r.prim, r.base, r.minIndex, r.numVerts, r.start, r.count);
                else
                    g_realDrawPrim(dev, (D3DPRIMITIVETYPE)r.prim, r.start, r.count);
                ++g_lastReplayDraws;
            }
        }
    }
    dev->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, F2D(0.0f));
    return true;
}

// The client's own shadow maps: off while ours stands in, the player's level back after.
static void StockShadows(bool ours)
{
    if (!g_stockOk) return;
    __try {
        int q = kShadowQuality;
        if (ours && q > 0) {
            g_stockSaved = q;
            ((SetShadowQuality_t)kSetShadowQuality)(0);
            Log("the client's shadow maps (level %d) are off while the Centurion shadows are on", q);
        } else if (!ours && g_stockSaved > 0) {
            if (q == 0)
                ((SetShadowQuality_t)kSetShadowQuality)(g_stockSaved);
            Log("the client's shadow maps are back at level %d", g_stockSaved);
            g_stockSaved = 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_stockOk = false;
        Log("switching the client's shadow maps faulted; they are left alone");
    }
}

// The client's own shadow maps are drawing (its shadow level is above 0).
// Unknown counts as drawing, so a fault never stacks our long march on theirs.
static bool StockShadowsDrawing()
{
    if (!g_stockOk) return true;
    __try {
        return kShadowQuality > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return true;
    }
}

// --- casters from the sun's side: the game's own shadow scene
// The client culls its world for the camera, so the frame's own draws miss
// every caster off screen (a building behind you, an arch above the view): its
// shadow would come and go as the camera turns. The client's shadow-map code
// (0x875F80, idle at level 0) has a scene of its own that culls models,
// doodads, units and buildings for an orthographic box seen from the sun. Once
// a frame, where the client would update its shadow maps (0x79AC21, in the
// world update, before the frame is drawn), we run that scene's player-map
// sequence for each cascade with our box: init (0x8753F0), setup (0x7BAFD0:
// lookAt from 2000 yd up the light, ortho 1..4000), frustum (0x983990), cull
// (0x7BD200, every caster kind: 0xD), render (0x7BBC50). Its draws come through
// our device hooks while g_lightSpace is set: recorded with their cascade and
// skipped, so nothing reaches the screen; its clears (0x7BC1AA, 0x7BBC96) are
// swallowed. The replay draws them with view -> world -> our cascade, where the
// camera's own model draws went before. Terrain comes from the client's terrain
// box query after each cascade ("terrain from the sun's side"), and from the
// camera's draws as before.
static const DWORD kSiteSunShadows  = 0x0079AC21;   // call 0x7BB570 (the client's shadow update)
static const DWORD kSunShadows      = 0x007BB570;
static const BYTE  kSunShadowsSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x24, 0xA1, 0xA8, 0x04, 0xCE };
static const DWORD kSiteShClear     = 0x007BC1AA;   // call 0x6813B0: gx clear (3, white) before the casters
static const DWORD kGxClear         = 0x006813B0;
static const BYTE  kGxClearSig[]    = { 0x55, 0x8B, 0xEC, 0x8B, 0x55, 0x0C, 0x8B, 0x0D, 0x88, 0xDF };
static const DWORD kSiteShEmpty     = 0x007BBC96;   // call 0x7BB830: clear the map, nothing to cast
static const DWORD kShEmpty         = 0x007BB830;
static const BYTE  kShEmptySig[]    = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x1C, 0x8B, 0x0D, 0x88, 0xDF };
static const DWORD kShCtxInit       = 0x008753F0;   // thiscall(ctx)
static const BYTE  kShCtxInitSig[]  = { 0xD9, 0xEE, 0x53, 0x56, 0x8B, 0xF1, 0xD9, 0x56, 0x24, 0x57 };
static const DWORD kShFrustum       = 0x00983990;   // thiscall(view, planes out), ret 4
static const BYTE  kShFrustumSig[]  = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x18, 0x6A, 0x08 };
static const DWORD kGxGetTarget     = 0x00682D50;   // thiscall(gx, index, &target), ret 8
static const BYTE  kGxGetTargetSig[] = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x8B, 0x55, 0x0C };
// the scene's callbacks, registered by 0x7BD3A0
#define kShSetupFn   (*(const DWORD*)0x00D4315C)
#define kShCullFn    (*(const DWORD*)0x00D43160)
#define kShRenderFn  (*(const DWORD*)0x00D43164)
static const DWORD kShSetupExpect = 0x007BAFD0, kShCullExpect = 0x007BD200, kShRenderExpect = 0x007BBC50;
#define kShLightDir  ((float*)0x00D43180)           // the way the light travels (setup reads it)
// the scene's context (0xB8C bytes on 0x875F80's stack), per view i
static const DWORD kCtx_Size = 0xB8C, kCtx_Flags = 0x0, kCtx_Planes = 0x24, kCtx_View = 0x6C,
                   kCtx_ViewStride = 0xF4, kCtx_Center = 0x930, kCtx_Box = 0x964, kCtx_Rect = 0x994,
                   kCtx_Proj = 0x9C4, kCtx_Last = 0xA84, kCtx_Combined = 0xA88;
static const DWORD kShAllCasters = 0xD;             // units | doodads | static doodads, + map objects

typedef void (__fastcall* ShCtxInit_t)(void* ctx, void* unused);
typedef void (__fastcall* ShFrustum_t)(void* view, void* unused, void* planes);
typedef void (__fastcall* GxGetTarget_t)(void* gx, void* unused, int index, void** out);
typedef int  (__cdecl*    ShSetup_t)(void* view, void* proj, const float* up, void* ctx, int index);
typedef int  (__cdecl*    ShCull_t)(void* ctx, int stagger);
typedef int  (__cdecl*    ShRender_t)(void* ctx, int index, void* target, void* target2, const float* up);
typedef void (__cdecl*    GxClear_t)(int flags, int color);
typedef void (__cdecl*    ShEmpty_t)(void* target, void* target2, const float* rect);

static bool g_shOk = false;                         // the scene's code checked and hooked
static __declspec(align(16)) BYTE g_shCtx[0xC00];
static float g_shUp[16] = { 1, 0, 0 };
static bool  g_saidShCallbacks = false;

static void __cdecl ShClearStub(int flags, int color)
{
    if (g_lightSpace) { ++g_lsClears; return; }
    ((GxClear_t)kGxClear)(flags, color);
}

static void __cdecl ShEmptyStub(void* target, void* target2, const float* rect)
{
    if (g_lightSpace) { ++g_lsClears; return; }
    ((ShEmpty_t)kShEmpty)(target, target2, rect);
}

static bool OwnBegin(IDirect3DDevice9* dev, bool hold)
{
    if (g_ownOn) return true;
    if (!dev || !g_smSurf || !g_smColor || !g_psSmSolid || !g_realSetRT || !g_realSetVP || !g_realSetRS ||
        !g_realSetPS)
        return false;
    memset(&g_game, 0, sizeof(g_game));
    dev->GetRenderTarget(0, &g_game.rt);
    dev->GetDepthStencilSurface(&g_game.ds);
    dev->GetViewport(&g_game.vp);
    dev->GetPixelShader(&g_game.ps);
    for (int i = 0; i < kOwnRSCount; ++i)
        dev->GetRenderState(kOwnRS[i], &g_game.rs[i]);
    DWORD slope;
    memcpy(&slope, &g_smSlopeBias, 4);
    const DWORD ours[kOwnRSCount] = { D3DZB_TRUE, TRUE, D3DCMP_LESSEQUAL, FALSE, FALSE, 0, D3DCULL_NONE,
                                      D3DFILL_SOLID, FALSE, FALSE, 0, 0, slope };
    g_realSetRT(dev, 0, g_smColor);
    g_realSetDS(dev, g_smSurf);
    g_realSetPS(dev, g_psSmSolid);
    g_ownPs = g_psSmSolid;
    for (int i = 0; i < kOwnRSCount; ++i)
        if (g_game.rs[i] != ours[i]) g_realSetRS(dev, kOwnRS[i], ours[i]);
    g_ownDev = dev;
    g_ownOn = true;
    g_ownHold = hold;
    return true;
}

static void OwnEnd()
{
    if (!g_ownOn) return;
    g_ownHold = false;
    g_ownOn = false;
    IDirect3DDevice9* dev = g_ownDev;
    if (g_game.rt) g_realSetRT(dev, 0, g_game.rt);
    g_realSetDS(dev, g_game.ds);
    g_realSetVP(dev, &g_game.vp);
    g_realSetPS(dev, g_game.ps);
    for (int i = 0; i < kOwnRSCount; ++i)
        g_realSetRS(dev, kOwnRS[i], g_game.rs[i]);
    RELEASE(g_game.rt);
    RELEASE(g_game.ds);
    RELEASE(g_game.ps);
    g_ownPs = NULL;
}

static bool EnsureShadowMap(IDirect3DDevice9* dev, UINT w, UINT h);

static void LightSpaceBegin(int i, const float* center, float extent, const float* cam)
{
    LightSpace& s = g_ls[i];
    memset(&s, 0, sizeof(s));
    memcpy(s.center, center, sizeof(s.center));
    memcpy(s.cam, cam, sizeof(s.cam));
    s.extent = extent;
    g_lightSpace = i + 1;
    if (i + 1 > g_lsCount) g_lsCount = i + 1;
    // its cascade of the atlas, cleared, takes the draws as they come
    IDirect3DDevice9* dev = g_capDev;
    if (dev && g_capturing && i < g_smCascades &&
        EnsureShadowMap(dev, (UINT)(g_smSize * g_smCascades), (UINT)g_smSize) && OwnBegin(dev, true)) {
        D3DVIEWPORT9 vp = { (DWORD)(i * g_smSize), 0, (DWORD)g_smSize, (DWORD)g_smSize, 0.0f, 1.0f };
        g_realSetVP(dev, &vp);
        dev->Clear(0, NULL, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
        s.atlas = true;
    }
}

static void LightSpaceEnd()
{
    g_lightSpace = 0;
    OwnEnd();
}

// --- terrain from the sun's side
// The game's shadow scene casts models, doodads and buildings but no terrain,
// and the camera's terrain draws hold only the chunks the camera sees, so a
// mesa or hill out of view (or above the top of the screen) cast nothing and
// terrain shadows came and went as the camera turned. The client's own box
// query (0x7A6AF0, flags 0x100 = terrain; the ground-target circle draws the
// terrain under it with it) returns every loaded chunk inside a box, holes left
// out, whatever the camera sees. A record (0x24 bytes at 0xCD8080, count
// [0xCB752C], at most 32): +0 the chunk's placement (row vectors, translation
// at +0x30), +4 the shared vertex grid 0xD25498 (x, y; 145 of 12 bytes), +0xC
// the chunk's heights (z), +0x10 its triangles (16-bit indices into the 145),
// +0x18 their count, +0x1C/+0x1E the lowest/highest index, +0x20 the chunk.
// The ground under each cascade, stretched towards the sun by SunTerrainReach,
// is asked for in tiles of 4 x 4 chunks (one query each, under the 32 cap),
// kept as managed buffers in tile-local yards (terrain does not change; the
// cache goes on a map change) and drawn into the cascade with its W.
static const DWORD kTerrQuery      = 0x007A6AF0;   // cdecl(box: min xyz, max xyz; out; flags) -> al
static const BYTE  kTerrQuerySig[] = { 0x55, 0x8B, 0xEC, 0x53, 0x56, 0x8B, 0x75, 0x10, 0x32, 0xDB,
                                       0xF7, 0xC6, 0xF0, 0x00, 0x03, 0x00 };
static const DWORD kTerrQState     = 0x00CB7528;   // flags (1 = full), records, -, indices used, matrices used
static const DWORD kTerrQRecords   = 0x00CD8080;
static const DWORD kTerrQRecSize   = 0x24, kTerrQMax = 32, kTerrQTerrain = 0x100;
#define kTerrMapId (*(const int*)0x00ADFBC4)
static const float kTerrTileYards  = 4.0f * 100.0f / 3.0f;   // 4 chunks of 33.33 yd
static const int   kTerrTiles      = 192;
static const int   kTerrFillsPerFrame = 6;
typedef BYTE (__cdecl* TerrQuery_t)(const float* box, void* out, DWORD flags);

struct TerrTile {
    bool used;
    int tx, ty;
    IDirect3DVertexBuffer9* vb;
    IDirect3DIndexBuffer9* ib;
    UINT verts, tris;
    DWORD filled, seen;                // frame numbers
};
static TerrTile g_tt[kTerrTiles];
static bool  g_terrOk = false;           // the query's code checked
static IDirect3DDevice9* g_ttDev = NULL;
static int   g_ttMap = -1;
static IDirect3DVertexShader9* g_vsTerr = NULL;
static IDirect3DVertexDeclaration9* g_declTerr = NULL;
static int   g_ttFills = 0;              // queries left this frame
static unsigned g_ttDrawn[2], g_ttTris[2], g_ttMissing[2], g_ttQueries = 0, g_ttFull = 0, g_ttBad = 0;
static bool  g_ttSaidFirst = false;

static void TerrRelease(TerrTile& t)
{
    RELEASE(t.vb);
    RELEASE(t.ib);
    memset(&t, 0, sizeof(t));
}

static void TerrClear()
{
    for (int i = 0; i < kTerrTiles; ++i)
        TerrRelease(g_tt[i]);
}

// One tile from the client's query, into managed buffers. false = a fault or
// no room: the tile stays empty and is asked again later.
static bool TerrFill(IDirect3DDevice9* dev, TerrTile& t)
{
    static float verts[kTerrQMax * 145 * 3];
    static WORD  idx[kTerrQMax * 256 * 3];
    RELEASE(t.vb);
    RELEASE(t.ib);
    t.verts = t.tris = 0;
    t.filled = g_frameNo;
    float x0 = t.tx * kTerrTileYards, y0 = t.ty * kTerrTileYards;
    // just inside the tile, so the chunks next to it are not touched
    float box[6] = { x0 + 0.25f, y0 + 0.25f, -30000.0f, x0 + kTerrTileYards - 0.25f, y0 + kTerrTileYards - 0.25f,
                     30000.0f };
    UINT nv = 0, ni = 0;
    DWORD records = 0, full = 0;
    __try {
        DWORD* st = (DWORD*)kTerrQState;
        st[0] = st[1] = st[2] = st[3] = st[4] = 0;
        BYTE out[256] = {};
        ((TerrQuery_t)kTerrQuery)(box, out, kTerrQTerrain);
        records = st[1];
        full = st[0] & 1;
        if (records > kTerrQMax) records = kTerrQMax;
        for (DWORD r = 0; r < records; ++r) {
            const BYTE* rec = (const BYTE*)(kTerrQRecords + r * kTerrQRecSize);
            const float* M = *(const float* const*)(rec + 0x00);
            const float* grid = *(const float* const*)(rec + 0x04);
            const float* h = *(const float* const*)(rec + 0x0C);
            const WORD* ix = *(const WORD* const*)(rec + 0x10);
            UINT count = *(const WORD*)(rec + 0x18);
            UINT lo = *(const WORD*)(rec + 0x1C), hi = *(const WORD*)(rec + 0x1E);
            if (!M || !grid || !h || !ix || !count || count % 3 || hi >= 145 || lo > hi) { ++g_ttBad; continue; }
            UINT n = hi - lo + 1;
            if (nv + n > kTerrQMax * 145 || ni + count > kTerrQMax * 256 * 3) break;
            bool ok = true;
            for (UINT i = 0; i < n && ok; ++i) {
                float gx = grid[(lo + i) * 3], gy = grid[(lo + i) * 3 + 1], gz = h[lo + i];
                float* o = verts + (nv + i) * 3;
                o[0] = gx * M[0] + gy * M[4] + gz * M[8] + M[12] - x0;
                o[1] = gx * M[1] + gy * M[5] + gz * M[9] + M[13] - y0;
                o[2] = gx * M[2] + gy * M[6] + gz * M[10] + M[14];
                ok = _finite(o[0]) && _finite(o[1]) && _finite(o[2]) && fabsf(o[0]) < 1000.0f &&
                     fabsf(o[1]) < 1000.0f && fabsf(o[2]) < 20000.0f;
            }
            for (UINT k = 0; k < count && ok; ++k)
                ok = ix[k] >= lo && ix[k] <= hi;
            if (!ok) { ++g_ttBad; continue; }
            for (UINT k = 0; k < count; ++k)
                idx[ni + k] = (WORD)(nv + ix[k] - lo);
            nv += n;
            ni += count;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_terrOk = false;
        Log("fault 0x%08lX in the terrain box query: terrain casts from the camera's draws only for this session",
            GetExceptionCode());
        return false;
    }
    ++g_ttQueries;
    if (full) ++g_ttFull;
    if (!g_ttSaidFirst && records) {
        g_ttSaidFirst = true;
        const BYTE* rec = (const BYTE*)kTerrQRecords;
        const float* M = *(const float* const*)rec;
        Log("terrain from the sun's side: first tile (%d, %d) map %d: %lu chunks, %u triangles%s; chunk 0 at "
            "%.1f %.1f %.1f, tile vertex 0 at %.1f %.1f %.1f (tile origin %.1f %.1f), camera %.1f %.1f %.1f",
            t.tx, t.ty, kTerrMapId, records, ni / 3, full ? " (query full)" : "", M ? M[12] : 0.0f,
            M ? M[13] : 0.0f, M ? M[14] : 0.0f, nv ? verts[0] : 0.0f, nv ? verts[1] : 0.0f, nv ? verts[2] : 0.0f,
            x0, y0, kCameraPos[0], kCameraPos[1], kCameraPos[2]);
    }
    if (!ni)
        return true;
    void* p = NULL;
    if (FAILED(dev->CreateVertexBuffer(nv * 12, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &t.vb, NULL)) ||
        FAILED(dev->CreateIndexBuffer(ni * 2, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &t.ib, NULL))) {
        RELEASE(t.vb);
        RELEASE(t.ib);
        return false;
    }
    if (SUCCEEDED(t.vb->Lock(0, 0, &p, 0))) { memcpy(p, verts, nv * 12); t.vb->Unlock(); }
    else { RELEASE(t.vb); RELEASE(t.ib); return false; }
    if (SUCCEEDED(t.ib->Lock(0, 0, &p, 0))) { memcpy(p, idx, ni * 2); t.ib->Unlock(); }
    else { RELEASE(t.vb); RELEASE(t.ib); return false; }
    t.verts = nv;
    t.tris = ni / 3;
    return true;
}

static TerrTile* TerrGet(IDirect3DDevice9* dev, int tx, int ty)
{
    TerrTile* t = NULL;
    TerrTile* spare = NULL;   // a free slot, else the one drawn longest ago (never one drawn this frame)
    for (int i = 0; i < kTerrTiles; ++i) {
        TerrTile& c = g_tt[i];
        if (c.used) {
            if (c.tx == tx && c.ty == ty) { t = &c; break; }
            if (c.seen != g_frameNo && (!spare || (spare->used && c.seen < spare->seen))) spare = &c;
        } else if (!spare || spare->used) {
            spare = &c;
        }
    }
    // asked again now and then: an empty tile may be ground not loaded yet, a
    // full one may have been asked while its chunks were still coming in
    bool stale = t && g_frameNo - t->filled > (t->tris ? 600u : 60u);
    if (t && (!stale || g_ttFills <= 0)) { t->seen = g_frameNo; return t; }
    if (g_ttFills <= 0 || (!t && !spare)) return NULL;
    if (!t) {
        TerrRelease(*spare);
        t = spare;
        t->used = true;
        t->tx = tx;
        t->ty = ty;
    }
    --g_ttFills;
    t->seen = g_frameNo;
    TerrFill(dev, *t);
    return t;
}

// Cascade c's ground from the sun's side, into its part of the atlas. Inside
// LightSpaceBegin/End (our depth target and states are set); the game's vertex
// shader, declaration, stream 0, indices and c0..c3 are put back.
static void DrawSunTerrain(IDirect3DDevice9* dev, int c)
{
    if (c < 0 || c > 1) return;
    g_ttDrawn[c] = g_ttTris[c] = g_ttMissing[c] = 0;
    LightSpace& s = g_ls[c];
    if (!g_terrSun || !g_terrOk || !dev || !g_ownOn || !s.atlas || !s.wOk || s.bad || !g_realSetVS)
        return;
    if (dev != g_ttDev || kTerrMapId != g_ttMap) {
        TerrClear();
        g_ttDev = dev;
        g_ttMap = kTerrMapId;
    }
    if (!g_vsTerr && FAILED(dev->CreateVertexShader((const DWORD*)kLightingShadowTerrain, &g_vsTerr))) return;
    if (!g_declTerr) {
        static const D3DVERTEXELEMENT9 elems[] = {
            { 0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
            D3DDECL_END()
        };
        if (FAILED(dev->CreateVertexDeclaration(elems, &g_declTerr))) return;
    }
    // the ground the cascade's receivers stand on, and the way to the sun
    double R = s.extent;
    double d[3] = { g_prevTravel[0], g_prevTravel[1], g_prevTravel[2] };
    double dl = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(dl > 1e-6) || !(R > 0) || !_finite(R)) return;
    for (int k = 0; k < 3; ++k) d[k] /= dl;
    double dxy = sqrt(d[0] * d[0] + d[1] * d[1]), down = -d[2];
    double reach = 0, ux = 0, uy = 0;
    if (dxy > 1e-3) {
        reach = g_terrReach;
        if (down > 1e-3 && g_terrRise * dxy / down < reach) reach = g_terrRise * dxy / down;
        ux = d[0] / dxy;
        uy = d[1] / dxy;
    }
    double cx = s.center[0], cy = s.center[1], sx = cx - ux * reach, sy = cy - uy * reach;
    int tx0 = (int)floor(((cx < sx ? cx : sx) - R) / kTerrTileYards);
    int tx1 = (int)floor(((cx > sx ? cx : sx) + R) / kTerrTileYards);
    int ty0 = (int)floor(((cy < sy ? cy : sy) - R) / kTerrTileYards);
    int ty1 = (int)floor(((cy > sy ? cy : sy) + R) / kTerrTileYards);
    if (tx1 - tx0 > 14) { int m = (tx0 + tx1) / 2; tx0 = m - 7; tx1 = m + 7; }
    if (ty1 - ty0 > 14) { int m = (ty0 + ty1) / 2; ty0 = m - 7; ty1 = m + 7; }
    // the game's state
    IDirect3DVertexShader9* vs = NULL;
    IDirect3DVertexDeclaration9* decl = NULL;
    IDirect3DVertexBuffer9* vb = NULL;
    IDirect3DIndexBuffer9* ib = NULL;
    UINT off = 0, stride = 0;
    float saved[4][4];
    dev->GetVertexShader(&vs);
    dev->GetVertexDeclaration(&decl);
    dev->GetStreamSource(0, &vb, &off, &stride);
    dev->GetIndices(&ib);
    bool constsOk = SUCCEEDED(dev->GetVertexShaderConstantF(0, &saved[0][0], 4));
    if (constsOk) {
        D3DVIEWPORT9 vp = { (DWORD)(c * g_smSize), 0, (DWORD)g_smSize, (DWORD)g_smSize, 0.0f, 1.0f };
        g_realSetVP(dev, &vp);
        if (g_ownPs != g_psSmSolid) { g_realSetPS(dev, g_psSmSolid); g_ownPs = g_psSmSolid; }
        g_realSetVS(dev, g_vsTerr);
        dev->SetVertexDeclaration(g_declTerr);
        for (int ty = ty0; ty <= ty1; ++ty)
            for (int tx = tx0; tx <= tx1; ++tx) {
                // whole tiles the receivers' circle and its run towards the sun miss are left out
                double qx = (tx + 0.5) * kTerrTileYards, qy = (ty + 0.5) * kTerrTileYards;
                double px = qx - cx, py = qy - cy;
                double along = px * -ux + py * -uy;
                if (along < 0) along = 0;
                if (along > reach) along = reach;
                double ex = px + ux * along, ey = py + uy * along;
                double lim = R + kTerrTileYards * 0.7072;
                if (ex * ex + ey * ey > lim * lim) continue;
                TerrTile* t = TerrGet(dev, tx, ty);
                if (!t) { ++g_ttMissing[c]; continue; }
                if (!t->tris) continue;
                // tile-local -> world -> clip: W with the tile origin folded into its last row
                double o[3] = { tx * (double)kTerrTileYards, ty * (double)kTerrTileYards, 0.0 };
                float cols[4][4];
                for (int k = 0; k < 4; ++k) {
                    double last = s.W[12 + k];
                    for (int j = 0; j < 3; ++j) last += o[j] * s.W[j * 4 + k];
                    cols[k][0] = (float)s.W[0 * 4 + k];
                    cols[k][1] = (float)s.W[1 * 4 + k];
                    cols[k][2] = (float)s.W[2 * 4 + k];
                    cols[k][3] = (float)last;
                }
                g_realSetConstF(dev, 0, &cols[0][0], 4);
                dev->SetStreamSource(0, t->vb, 0, 12);
                dev->SetIndices(t->ib);
                g_realDrawIdx(dev, D3DPT_TRIANGLELIST, 0, 0, t->verts, 0, t->tris);
                ++g_ttDrawn[c];
                g_ttTris[c] += t->tris;
            }
        g_realSetConstF(dev, 0, &saved[0][0], 4);
    }
    g_realSetVS(dev, vs);
    dev->SetVertexDeclaration(decl);
    dev->SetStreamSource(0, vb, off, stride);
    dev->SetIndices(ib);
    RELEASE(vs);
    RELEASE(decl);
    RELEASE(vb);
    RELEASE(ib);
}

bool Lighting_InShadowScene() { return g_lightSpace != 0 || g_ownHold; }

static bool ReadGxNow(float* view, float* proj)
{
    BYTE* gx = kGxDevice;
    if (!gx) return false;
    DWORD index = *(DWORD*)(gx + kGx_ViewIndex);
    if (index >= kGx_ViewDepth) return false;
    memcpy(view, gx + kGx_ViewBase + index * kGx_ViewStride, 64);
    memcpy(proj, gx + kGx_Projection, 64);
    return Finite(view, 16) && Finite(proj, 16);
}

static void LightSkip(const char* why)
{
    g_lsSkip = why;
    if (why != g_lsSkipSaid && g_lsSkipLogs < 40) {
        ++g_lsSkipLogs;
        Log("frame %lu: casters from the sun's side: %s", g_frameNo, why);
    }
    g_lsSkipSaid = why;
}

static void LightWindow()
{
    if (!g_shOk) { LightSkip("the game's shadow scene is not hooked"); return; }
    if (g_failed || !g_active || !SM_ON) { LightSkip("lighting or the shadow map is off"); return; }
    if (g_inPass) { LightSkip("inside our own pass"); return; }
    if (!g_prevCasOk) { LightSkip("no cascades fitted yet (no sun, or the first frame)"); return; }
    if (kShSetupFn != kShSetupExpect || kShCullFn != kShCullExpect || kShRenderFn != kShRenderExpect) {
        if (!g_saidShCallbacks)
            Log("game shadow scene: its callbacks are 0x%08lX 0x%08lX 0x%08lX, not the stock ones; casters come "
                "from the camera only", kShSetupFn, kShCullFn, kShRenderFn);
        g_saidShCallbacks = true;
        LightSkip("the scene's callbacks are not the stock ones");
        return;
    }
    BYTE* gx = kGxDevice;
    if (!gx || !Finite(kCameraPos, 3)) { LightSkip("no CGxDevice or camera"); return; }
    IDirect3DDevice9* dev = *(IDirect3DDevice9**)(gx + kGx_D3DDevice);
    if (!dev || dev != g_dev || !g_smHooked) { LightSkip("not our hooked device"); return; }
    // The recording runs from Present to our pass. If the client updates its
    // shadows after our pass (before Present), nothing is recording: start it
    // here and let Present keep it. A previous run nobody used is dropped.
    if (!g_capturing || g_lsDone) {
        __try { ArmCapture(dev); } __except (EXCEPTION_EXECUTE_HANDLER) { g_capturing = false; }
        if (!g_capturing) { LightSkip("the recording could not start"); return; }
        g_lsOwnArm = true;
    }
    g_lsDone = false;
    g_ttFills = kTerrFillsPerFrame;
    FrameCheck_Enter(dev, kFcScene);
    float saved[3];
    memcpy(saved, kShLightDir, sizeof(saved));
    __try {
        // NULL is the default back buffer: 0x7BBC50 saves and restores it the same way
        void* target = NULL;
        ((GxGetTarget_t)kGxGetTarget)(gx, NULL, 0, &target);
        BYTE* ctx = g_shCtx;
        memset(ctx, 0, sizeof(g_shCtx));
        ((ShCtxInit_t)kShCtxInit)(ctx, NULL);
        memcpy(kShLightDir, g_prevTravel, sizeof(g_prevTravel));
        float cam[3] = { kCameraPos[0], kCameraPos[1], kCameraPos[2] };
        float d[3] = { cam[0] - g_prevCam[0], cam[1] - g_prevCam[1], cam[2] - g_prevCam[2] };
        float moved = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        int n = g_prevCasCount;
        float center[2][3], extent[2];
        for (int i = 0; i < n; ++i) {
            // The box is the cascade we look the map up in: last frame's sphere
            // moved with the camera, a little margin for the turn since (beyond
            // it the far cascade answers), a steady size, whole texels.
            for (int k = 0; k < 3; ++k) center[i][k] = g_prevCenter[i][k] + d[k];
            extent[i] = g_prevRad[i] * 1.05f + 2.0f;
            (void)moved;
            float* c = (float*)(ctx + kCtx_Center + 12 * i);
            c[0] = center[i][0]; c[1] = center[i][1]; c[2] = center[i][2];
            float* box = (float*)(ctx + kCtx_Box + 16 * i);
            box[0] = -extent[i]; box[1] = extent[i]; box[2] = -extent[i]; box[3] = extent[i];
            float* rect = (float*)(ctx + kCtx_Rect + 16 * i);
            rect[0] = 0; rect[1] = 1; rect[2] = 0; rect[3] = 1;
            g_shUp[0] = 1; g_shUp[1] = 0; g_shUp[2] = 0;
            ((ShSetup_t)kShSetupFn)(ctx + kCtx_View + kCtx_ViewStride * i, ctx + kCtx_Proj + 64 * i, g_shUp, ctx, i);
            {
                // whole texels on the light's own axes, which stay put for a given
                // sun: shadow edges do not crawl as the box follows the camera
                const float* V = (const float*)(ctx + kCtx_View + kCtx_ViewStride * i);
                double ax[2][3] = { { V[0], V[4], V[8] }, { V[1], V[5], V[9] } };
                double l0 = sqrt(ax[0][0] * ax[0][0] + ax[0][1] * ax[0][1] + ax[0][2] * ax[0][2]);
                double l1 = sqrt(ax[1][0] * ax[1][0] + ax[1][1] * ax[1][1] + ax[1][2] * ax[1][2]);
                double dt = ax[0][0] * ax[1][0] + ax[0][1] * ax[1][1] + ax[0][2] * ax[1][2];
                double texel = 2.0 * extent[i] / g_smSize;
                if (fabs(l0 - 1) < 1e-3 && fabs(l1 - 1) < 1e-3 && fabs(dt) < 1e-3 && texel > 0) {
                    double ctr[3] = { center[i][0], center[i][1], center[i][2] };
                    for (int a = 0; a < 2; ++a) {
                        double t = ctr[0] * ax[a][0] + ctr[1] * ax[a][1] + ctr[2] * ax[a][2];
                        double off = t - floor(t / texel) * texel;
                        for (int k = 0; k < 3; ++k) ctr[k] -= off * ax[a][k];
                    }
                    for (int k = 0; k < 3; ++k) center[i][k] = (float)ctr[k];
                    c[0] = center[i][0]; c[1] = center[i][1]; c[2] = center[i][2];
                    g_shUp[0] = 1; g_shUp[1] = 0; g_shUp[2] = 0;
                    ((ShSetup_t)kShSetupFn)(ctx + kCtx_View + kCtx_ViewStride * i, ctx + kCtx_Proj + 64 * i, g_shUp,
                                            ctx, i);
                }
            }
            ((ShFrustum_t)kShFrustum)(ctx + kCtx_View + kCtx_ViewStride * i, NULL, ctx + kCtx_Planes + 24 * i);
            *(DWORD*)(ctx + kCtx_Flags + 4 * i) = kShAllCasters;
        }
        *(int*)(ctx + kCtx_Last) = n - 1;
        *(int*)(ctx + kCtx_Combined) = 0;
        ((ShCull_t)kShCullFn)(ctx, 0);
        for (int i = 0; i < n; ++i) {
            g_shUp[0] = 1; g_shUp[1] = 0; g_shUp[2] = 0;
            LightSpaceBegin(i, center[i], extent[i], cam);
            ((ShRender_t)kShRenderFn)(ctx, i, target, NULL, g_shUp);
            DrawSunTerrain(dev, i);
            LightSpaceEnd();
        }
        g_lsDone = true;
        LightSkip("ran");
        if (g_terrSun && g_terrOk && (g_logLeft > 0 || (g_frameNo % 3600) == 0))
            Log("frame %lu: terrain from the sun's side: cascade 0 %u tiles (%u triangles, %u not asked yet), "
                "cascade 1 %u tiles (%u, %u); %u tile queries so far (%u full, %u bad records), reach %.0f yd",
                g_frameNo, g_ttDrawn[0], g_ttTris[0], g_ttMissing[0], g_ttDrawn[1], g_ttTris[1], g_ttMissing[1],
                g_ttQueries, g_ttFull, g_ttBad, g_terrReach);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LightSpaceEnd();
        g_lsDone = false;
        g_shOk = false;
        Log("fault 0x%08lX in the game's shadow scene: casters come from the camera only for this session",
            GetExceptionCode());
    }
    memcpy(kShLightDir, saved, sizeof(saved));
    FrameCheck_Leave(dev, kFcScene);
}

// Replaces `call 0x7BB570` at 0x79AC21 (no arguments, cdecl): the client's own
// shadow update first (idle at level 0 but for its light direction), then ours.
static void __cdecl SunShadowsHook()
{
    g_colSun[0][0] = kAmbientColor; g_colSun[0][1] = kDirectColor;
    memcpy(g_shadowCam, kCameraPos, 12);
    ((void(__cdecl*)())kSunShadows)();
    g_colSun[1][0] = kAmbientColor; g_colSun[1][1] = kDirectColor;
    LightWindow();
    g_colSun[2][0] = kAmbientColor; g_colSun[2][1] = kDirectColor;
    g_colSunSeen = true;
}

// A projection judged wrong once (a loading screen, the character screen, a
// device Reset) used to switch that path off for the rest of the session:
// judged again after a Reset or a fresh world.
static void ForgetBadProjections()
{
    memset(g_layoutBad, 0, sizeof(g_layoutBad));
    memset(g_saidLayoutBad, 0, sizeof(g_saidLayoutBad));
    memset(g_saidLsBad, 0, sizeof(g_saidLsBad));
    memset(g_saidLsOk, 0, sizeof(g_saidLsOk));
    g_saidLsDevice = false;
    g_saidWorldDepth = (void*)1;
}

static HRESULT ResetInner(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp);

static HRESULT __stdcall ResetHook(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
{
    IDirect3DSurface9* before = g_ownDepth ? g_depthSurf : NULL;   // its address, for gx's saved copy
    HRESULT hr = ResetInner(dev, pp);
    RecheckDeviceHooks(dev, "Reset");              // the runtime rewrites some of its methods on Reset
    if (SUCCEEDED(hr) && before && before != g_depthSurf) {
        g_deadDepth = before;
        g_saidDeadDepth = false;
        // gx's saved copy of the bound depth: point it at what is bound now
        IDirect3DSurface9* now = NULL;
        HRESULT got = g_realGetDS ? g_realGetDS(dev, &now) : dev->GetDepthStencilSurface(&now);
        if (FAILED(got)) now = NULL;
        __try {
            if (*kGxSavedDepth == before) {
                *kGxSavedDepth = now;           // raw and unreferenced, as gx keeps it
                Log("Reset: gx's saved depth pointed at the released depth %p; now %p", (void*)before, (void*)now);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (now) now->Release();
    }
    return hr;
}

static HRESULT ResetInner(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
{
    ReleaseFrameObjects();
    ForgetBadProjections();
    bool own = g_ownDepth && pp && pp->EnableAutoDepthStencil &&
               pp->MultiSampleType == D3DMULTISAMPLE_NONE;
    D3DFORMAT format = pp ? pp->AutoDepthStencilFormat : D3DFMT_D24S8;
    if (g_ownDepth) {
        dev->SetDepthStencilSurface(NULL);
        ReleaseOwnDepth();
    }
    if (!own) {
        if (g_ownDepth)
            Log("Reset asks for multisampling or no depth: the automatic depth buffer is back, lighting off");
        g_ownDepth = false;
        return g_realReset(dev, pp);
    }
    D3DPRESENT_PARAMETERS used = *pp;
    used.EnableAutoDepthStencil = FALSE;
    HRESULT hr = g_realReset(dev, &used);
    if (SUCCEEDED(hr)) {
        BOOL autoDepth = pp->EnableAutoDepthStencil;
        *pp = used;
        pp->EnableAutoDepthStencil = autoDepth;
        pp->AutoDepthStencilFormat = format;
        if (!BindOwnDepth(dev, format))
            g_ownDepth = false;
    }
    return hr;
}

static void HookReset(IDirect3DDevice9* dev)
{
    void** vt = *(void***)dev;
    void** slot = &vt[kVtReset];
    if (*slot == (void*)&ResetHook)
        return;
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
        Log("could not hook Reset; lighting off");
        g_failed = true;
        return;
    }
    g_realReset = (Reset_t)*slot;
    *slot = (void*)&ResetHook;
    VirtualProtect(slot, sizeof(void*), old, &old);
}

static bool SupportsIntz(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type)
{
    D3DDISPLAYMODE mode;
    if (FAILED(d3d->GetAdapterDisplayMode(adapter, &mode)))
        return false;
    return SUCCEEDED(d3d->CheckDeviceFormat(adapter, type, mode.Format, D3DUSAGE_DEPTHSTENCIL,
                                            D3DRTYPE_TEXTURE, kIntz));
}

// Replaces `mov eax,[ecx+0x40]; call eax` at 0x68F4DE: same stdcall arguments.
static HRESULT __stdcall CreateDeviceHook(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND wnd,
                                          DWORD flags, D3DPRESENT_PARAMETERS* pp,
                                          IDirect3DDevice9** out)
{
    void* create = (*(void***)d3d)[kVtCreateDevice];
    bool wrapped = !InModule(create, "d3d9.dll");     // Lumenveil (or another wrapper)
    DWORD used = flags & ~(DWORD)D3DCREATE_PUREDEVICE;

    bool own = !wrapped && pp && out && pp->EnableAutoDepthStencil &&
               pp->MultiSampleType == D3DMULTISAMPLE_NONE && SupportsIntz(d3d, adapter, type);
    HRESULT hr;
    if (own) {
        D3DPRESENT_PARAMETERS p = *pp;
        p.EnableAutoDepthStencil = FALSE;
        hr = d3d->CreateDevice(adapter, type, wnd, used, &p, out);
        if (SUCCEEDED(hr)) {
            BOOL autoDepth = pp->EnableAutoDepthStencil;
            D3DFORMAT format = pp->AutoDepthStencilFormat;
            *pp = p;
            pp->EnableAutoDepthStencil = autoDepth;
            pp->AutoDepthStencilFormat = format;
            own = BindOwnDepth(*out, format);
        } else {
            Log("CreateDevice without the automatic depth failed (0x%08lX); retrying unchanged", hr);
            own = false;
            hr = d3d->CreateDevice(adapter, type, wnd, used, pp, out);
        }
    } else {
        hr = d3d->CreateDevice(adapter, type, wnd, used, pp, out);
    }
    if (FAILED(hr) && used != flags) {
        Log("CreateDevice without PUREDEVICE failed (0x%08lX); retrying with the client's flags", hr);
        own = false;
        hr = d3d->CreateDevice(adapter, type, wnd, flags, pp, out);
    }
    g_ownDepth = SUCCEEDED(hr) && own;
    Log("CreateDevice 0x%08lX: flags 0x%lX -> 0x%lX, %s, multisample %d, depth %s",
        hr, flags, used, wrapped ? "wrapped by another mod (its depth texture is used)" : "plain d3d9",
        pp ? (int)pp->MultiSampleType : -1,
        g_ownDepth ? "INTZ (ours)" : (wrapped ? "left to the wrapper" : "automatic (lighting off)"));
    if (SUCCEEDED(hr) && out && *out) {
        RenderScale_HookDevice(*out);      // first: its hooks sit under all of ours
        HookReset(*out);
        g_dev = *out;
        if (g_ownDepth) {                  // idle unless the map is on: [Lighting] ShadowMap works live
            HookShadowDevice(*out);
            g_curDepth = g_depthSurf;      // bound by BindOwnDepth, before the hook saw it
        }
    }
    return hr;
}

static bool EnsureObjects(IDirect3DDevice9* dev, UINT depthW, UINT depthH)
{
    if (!g_decl) {
        static const D3DVERTEXELEMENT9 elems[] = {
            { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
            D3DDECL_END()
        };
        if (FAILED(dev->CreateVertexDeclaration(elems, &g_decl)))
            return false;
    }
    if (!g_vs && FAILED(dev->CreateVertexShader((const DWORD*)kLightingVS, &g_vs)))
        return false;
    if (!g_psOcc && FAILED(dev->CreatePixelShader((const DWORD*)kLightingOcclusion, &g_psOcc)))
        return false;
    if (!g_psCmp && FAILED(dev->CreatePixelShader((const DWORD*)kLightingComposite, &g_psCmp)))
        return false;
    if (!g_psCount && FAILED(dev->CreatePixelShader((const DWORD*)kLightingCount, &g_psCount)))
        return false;
    if (!g_psPl && FAILED(dev->CreatePixelShader((const DWORD*)kLightingPointLights, &g_psPl)))
        return false;
    if (!g_cqOff && !g_cq[0][0]) {
        if (FAILED(dev->CreateQuery(D3DQUERYTYPE_OCCLUSION, NULL))) {
            g_cqOff = true;
            Log("occlusion queries not supported: the frame pixel counts stay off");
        } else {
            for (int k = 0; k < kCountKinds && !g_cqOff; ++k)
                for (int i = 0; i < kCountRing; ++i)
                    if (FAILED(dev->CreateQuery(D3DQUERYTYPE_OCCLUSION, &g_cq[k][i]))) { g_cqOff = true; break; }
            memset(g_cqUsed, 0, sizeof(g_cqUsed));
        }
    }
    if (!g_state && FAILED(dev->CreateStateBlock(D3DSBT_ALL, &g_state)))
        return false;
    UINT w = (UINT)ceilf(depthW * g_resolution), h = (UINT)ceilf(depthH * g_resolution);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (g_lowTex && (w != g_lowW || h != g_lowH)) {
        RELEASE(g_lowSurf);
        RELEASE(g_lowTex);
    }
    if (!g_lowTex) {
        if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8,
                                      D3DPOOL_DEFAULT, &g_lowTex, NULL)) ||
            FAILED(g_lowTex->GetSurfaceLevel(0, &g_lowSurf))) {
            RELEASE(g_lowTex);
            return false;
        }
        g_lowW = w;
        g_lowH = h;
    }
    return true;
}

// ------------------------------------------------------------ frame inputs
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

// The camera's view -> world and projection as the world is being drawn (the
// terrain's own space); a pointer so the offline test can stand in.
static bool ReadCamNow(float* v2w, float* proj)
{
    BYTE* gx = kGxDevice;
    float view[16];
    if (!gx || !ReadMatrices(gx, view, proj))
        return false;
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i)
            v2w[j * 4 + i] = view[i * 4 + j];
    v2w[3] = v2w[7] = v2w[11] = 0;
    for (int i = 0; i < 3; ++i)
        v2w[12 + i] = -(view[12] * view[i * 4 + 0] + view[13] * view[i * 4 + 1] + view[14] * view[i * 4 + 2]);
    v2w[15] = 1;
    if (fabsf(view[12]) + fabsf(view[13]) + fabsf(view[14]) < 1.0f && Finite(kCameraPos, 3))
        for (int i = 0; i < 3; ++i) v2w[12 + i] += kCameraPos[i];
    return Finite(v2w, 16);
}
static bool (*g_readCamNow)(float*, float*) = ReadCamNow;
static bool CamNow(float* v2w, float* proj) { return g_readCamNow(v2w, proj); }

// The game's linear fog (the same globals atmosphere.cpp reads).
static void ReadFog(float& start, float& end)
{
    float s = *(const float*)0x00D38B90, e = *(const float*)0x00D38B94;
    if (_finite(s) && _finite(e) && e > s) { start = s; end = e; }
}
static void (*g_readFog)(float&, float&) = ReadFog;

// A terrain draw of the camera's, into every cascade now (our state for the
// moment of the draw, the game's put back), with the cascade's light projection
// in the terrain shader's projection rows (c4..c7).
static void DrawTerrainNow(IDirect3DDevice9* d, bool indexed, D3DPRIMITIVETYPE prim, INT base, UINT minIndex,
                           UINT numVerts, UINT start, UINT count)
{
    int n = g_lsCount;
    if (g_terrReady == 0) {
        g_terrReady = -1;
        float v2w[16], proj[16], sg[3];
        if (g_readCamNow && g_readCamNow(v2w, proj) && ProjectionSigns(kLayoutR, proj, sg)) {
            for (int c = 0; c < n; ++c) {
                double m[16];
                for (int r = 0; r < 4; ++r)
                    for (int k = 0; k < 4; ++k) {
                        double v = 0;
                        for (int j = 0; j < 4; ++j) v += (double)v2w[r * 4 + j] * g_ls[c].W[j * 4 + k];
                        m[r * 4 + k] = v;
                    }
                for (int r = 0; r < 4; ++r)
                    for (int k = 0; k < 4; ++k)
                        g_terrRegs[c][r][k] = (float)(m[r * 4 + k] * (r < 3 ? sg[r] : 1.0f));   // R: rows
            }
            g_terrReady = 1;
        }
    }
    if (g_terrReady < 0) return;
    float saved[4][4];
    if (FAILED(d->GetVertexShaderConstantF(4, &saved[0][0], 4))) return;
    if (!OwnBegin(d, false)) return;
    for (int c = 0; c < n; ++c) {
        D3DVIEWPORT9 vp = { (DWORD)(c * g_smSize), 0, (DWORD)g_smSize, (DWORD)g_smSize, 0.0f, 1.0f };
        g_realSetVP(d, &vp);
        g_realSetConstF(d, 4, &g_terrRegs[c][0][0], 4);
        if (indexed) g_realDrawIdx(d, prim, base, minIndex, numVerts, start, count);
        else         g_realDrawPrim(d, prim, start, count);
    }
    g_realSetConstF(d, 4, &saved[0][0], 4);
    if (g_farDistance > 0)
        FarDrawInside(d, indexed, prim, base, minIndex, numVerts, start, count, kLayoutR);
    OwnEnd();
    ++g_terrDraws;
    ++g_capByLayout[kLayoutR];
    ++g_capDraws;
}

// The cascades our pass looks up when the map was drawn as the game drew: the
// game's light spaces (world -> clip W), from this frame's view.
static bool LightCascades(const FrameInputs& in, Cascade* out, int count)
{
    for (int c = 0; c < count; ++c) {
        const LightSpace& s = g_ls[c];
        if (!s.wOk) return false;
        Cascade& k = out[c];
        double m[16];
        for (int r = 0; r < 4; ++r)
            for (int q = 0; q < 4; ++q) {
                double v = 0;
                for (int j = 0; j < 4; ++j) v += (double)in.viewToWorld[r * 4 + j] * s.W[j * 4 + q];
                m[r * 4 + q] = v;
            }
        for (int i = 0; i < 16; ++i) { k.m[i] = (float)m[i]; k.w[i] = s.W[i]; }
        double hs = 0.5 * g_smSize, lo = (double)c * g_smSize;
        for (int j = 0; j < 4; ++j) {
            k.rowU[j] = (float)(m[j * 4 + 0] * hs + (j == 3 ? hs + lo : 0));
            k.rowV[j] = (float)(-m[j * 4 + 1] * hs + (j == 3 ? hs : 0));
            k.rowD[j] = (float)m[j * 4 + 2];
        }
        double sx = sqrt(s.W[0] * s.W[0] + s.W[4] * s.W[4] + s.W[8] * s.W[8]);
        double sz = sqrt(s.W[2] * s.W[2] + s.W[6] * s.W[6] + s.W[10] * s.W[10]);
        if (!(sx > 0) || !(sz > 0)) return false;
        k.texelYards = (float)(2.0 / (sx * g_smSize));
        k.biasDepth = (float)(g_smBias * sz);
        k.depthPerYard = (float)sz;
        k.radius = s.extent;
        memcpy(k.centerW, s.center, sizeof(k.centerW));
    }
    return true;
}

// --- the far map (ShadowQuality 2 and 3)
// A third shadow map past the cascades, from ShadowSplit-distance to
// FarShadowDistance, filled from the camera's own draws as the game draws them
// (the same reason as the live cascades: the client rewrites its buffers within
// the frame). Terrain only at High; Ultra adds the camera's building and model
// draws. Casters out of view cast nothing this far out, which at these ranges
// is a hill just off screen at a low angle. It has its own light matrix, fitted
// to this frame's camera at its first draw, along last frame's sun.
static Cascade g_farCas;
static float g_farRegs[3][4][4];       // per layout (kLayoutT, kLayoutR): the projection registers
static int   g_farSignOk[3];           // 0 not judged, 1 fitted, -1 left out

static bool EnsureFarMap(IDirect3DDevice9* dev)
{
    if (g_farTex && g_farW != (UINT)g_farSize) {
        RELEASE(g_farSurf); RELEASE(g_farTex); RELEASE(g_farColor);
    }
    if (g_farTex)
        return true;
    UINT n = (UINT)g_farSize;
    if (FAILED(dev->CreateTexture(n, n, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &g_farTex, NULL)) ||
        FAILED(g_farTex->GetSurfaceLevel(0, &g_farSurf)) ||
        (FAILED(dev->CreateRenderTarget(n, n, (D3DFORMAT)MAKEFOURCC('N', 'U', 'L', 'L'), D3DMULTISAMPLE_NONE, 0,
                                        FALSE, &g_farColor, NULL)) &&
         FAILED(dev->CreateRenderTarget(n, n, D3DFMT_R5G6B5, D3DMULTISAMPLE_NONE, 0, FALSE, &g_farColor, NULL)))) {
        RELEASE(g_farSurf); RELEASE(g_farTex); RELEASE(g_farColor);
        Log("far shadow map: could not create %ux%u", n, n);
        if (g_farSize > 2048) g_farSize = 2048;
        else g_farDistance = 0;
        return false;
    }
    g_farW = n;
    Log("far shadow map: %ux%u INTZ to %.0f yd (%s)", n, n, g_farDistance,
        g_farModels ? "terrain, buildings, models in view" : "terrain in view");
    return true;
}

// This frame's far matrix, and the far map cleared. Runs inside our own state.
static bool FarStart(IDirect3DDevice9* d)
{
    float v2w[16], proj[16];
    if (!g_prevCasOk || !g_readCamNow || !g_readCamNow(v2w, proj) || !EnsureFarMap(d))
        return false;
    double f[3] = { g_prevTravel[0], g_prevTravel[1], g_prevTravel[2] };
    double fl = sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (!(fl > 1e-4)) return false;
    for (int i = 0; i < 3; ++i) f[i] /= fl;
    double up[3] = { 0, 0, 1 };
    if (fabs(f[2]) > 0.99) { up[0] = 1; up[2] = 0; }
    double r[3] = { f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0] };
    double rl = sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    for (int i = 0; i < 3; ++i) r[i] /= rl;
    double u[3] = { r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0] };
    const double axes[3][3] = { { r[0], r[1], r[2] }, { u[0], u[1], u[2] }, { f[0], f[1], f[2] } };
    double from = g_smDistance * 0.8, to = g_farDistance;
    if (!(to > from + 10)) return false;
    FitCascade(v2w, proj, axes, from, to, g_farSize, 600.0, g_farCas);
    g_farCas.biasDepth = 0.3f * g_farCas.depthPerYard;
    memset(g_farSignOk, 0, sizeof(g_farSignOk));
    return true;
}

// The projection registers for one layout: S . (this camera's view -> far clip).
static bool FarRegs(int layout)
{
    if (g_farSignOk[layout])
        return g_farSignOk[layout] > 0;
    float v2w[16], proj[16], sg[3];
    g_farSignOk[layout] = -1;
    if (!g_readCamNow(v2w, proj) || !ProjectionSigns(layout, proj, sg))
        return false;
    float sm[16];
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) {
            double v = 0;
            for (int j = 0; j < 4; ++j) v += (double)v2w[r * 4 + j] * g_farCas.w[j * 4 + k];
            sm[r * 4 + k] = (float)(v * (r < 3 ? sg[r] : 1.0f));
        }
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 4; ++k)
            g_farRegs[layout][i][k] = layout == kLayoutT ? sm[k * 4 + i] : sm[i * 4 + k];   // T: columns, R: rows
    g_farSignOk[layout] = 1;
    return true;
}

// One draw into the far map, with our own state already set (OwnBegin); the
// caller's OwnEnd puts the game's target, depth, viewport and states back.
static void FarDrawInside(IDirect3DDevice9* d, bool indexed, D3DPRIMITIVETYPE prim, INT base, UINT minIndex,
                          UINT numVerts, UINT start, UINT count, BYTE layout)
{
    if (g_farState < 0) return;
    if (g_farState == 0 && !FarStart(d)) { g_farState = -1; return; }
    bool fresh = g_farState == 0;
    g_farState = 1;
    g_realSetRT(d, 0, g_farColor);
    g_realSetDS(d, g_farSurf);
    D3DVIEWPORT9 vp = { 0, 0, g_farW, g_farW, 0.0f, 1.0f };
    g_realSetVP(d, &vp);
    if (fresh)
        d->Clear(0, NULL, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
    if (!FarRegs(layout)) return;
    UINT reg = (UINT)kLayoutBase[layout];
    float saved[4][4], savedRef[4] = {};
    if (FAILED(d->GetVertexShaderConstantF(reg, &saved[0][0], 4))) return;
    DWORD ref = 0;
    IDirect3DBaseTexture9* tex = NULL;
    if (GameRS(d, D3DRS_ALPHATESTENABLE)) {
        d->GetRenderState(D3DRS_ALPHAREF, &ref);
        d->GetTexture(0, &tex);
    }
    bool alpha = tex != NULL;
    if (tex) tex->Release();
    IDirect3DPixelShader9* want = alpha ? g_psSmAlpha : g_psSmSolid;
    if (want != g_ownPs) { g_realSetPS(d, want); g_ownPs = want; }
    if (alpha) {
        d->GetPixelShaderConstantF(0, savedRef, 1);
        float c0[4] = { (ref > 255 ? 255 : ref) / 255.0f, 0, 0, 0 };
        d->SetPixelShaderConstantF(0, c0, 1);
    }
    g_realSetConstF(d, reg, &g_farRegs[layout][0][0], 4);
    if (indexed) g_realDrawIdx(d, prim, base, minIndex, numVerts, start, count);
    else         g_realDrawPrim(d, prim, start, count);
    g_realSetConstF(d, reg, &saved[0][0], 4);
    if (alpha) d->SetPixelShaderConstantF(0, savedRef, 1);
    ++g_farDraws;
}

// A camera draw the cascades do not take as it is drawn (models and buildings,
// or terrain on a frame the cascades are replayed): into the far map alone.
static void DrawFarNow(IDirect3DDevice9* d, bool indexed, D3DPRIMITIVETYPE prim, INT base, UINT minIndex,
                       UINT numVerts, UINT start, UINT count, BYTE layout)
{
    if (g_farState < 0 || !OwnBegin(d, false))
        return;
    FarDrawInside(d, indexed, prim, base, minIndex, numVerts, start, count, layout);
    OwnEnd();
}

static float Luminance(DWORD bgra)
{
    float r = ((bgra >> 16) & 0xFF) / 255.0f, g = ((bgra >> 8) & 0xFF) / 255.0f, b = (bgra & 0xFF) / 255.0f;
    return 0.2126f * r + 0.7152f * g + 0.0722f * b;
}

static bool PlayerOutdoors(bool& outdoors)
{
    __try {
        outdoors = true;
        UINT64 guid = ((GetActiveGuid_t)kGetActiveGuid)();
        if (!guid)
            return false;
        void* unit = ((ObjectPtr_t)kObjectPtr)((DWORD)guid, (DWORD)(guid >> 32), kTypeMaskPlayer,
                                                __FILE__, __LINE__);
        if (!unit)
            return false;
        outdoors = ((UnitOutdoors_t)kUnitOutdoors)(unit, NULL);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Register centurionGraphics once the world Lua exists (nametag.cpp's hook).
void Lighting_WorldLuaReady()
{
    ForgetBadProjections();
    if (!g_cvarOk) return;
    __try {
        ((CVarRegister_t)kCVarRegister)(kCVarName, 0, 0x10, g_enabled ? "1" : "0", NULL, 4, 0, 1, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_cvarOk = false;
        Log("registering %s faulted - the Video options box will not show", kCVarName);
    }
}

static void PollControls()
{
    DWORD now = GetTickCount();
    if (g_cvarOk && (int)(now - g_nextCVarMs) >= 0) {
        g_nextCVarMs = now + 250;
        BYTE* cv = (BYTE*)((CVarLookup_t)kCVarLookup)(kCVarName);
        const char* v = cv ? *(const char**)(cv + kCVarValue) : NULL;
        if (v && *v) {
            bool on = atoi(v) != 0;
            if (on != g_active) {
                g_active = on;
                g_enabled = on ? 1 : 0;
                g_logLeft = on ? g_logFrames : 0;
                WritePrivateProfileStringA("Lighting", "Enabled", on ? "1" : "0", g_ini);
                IniTime(g_iniTime);
                Log("%s = %s: graphics %s", kCVarName, v, on ? "on" : "off");
            }
        }
    }

    GfxOptions_Poll();                 // after the master switch: its ini write must not hide ours

    if (now - g_lastTick < 1000)
        return;
    g_lastTick = now;
    FILETIME t;
    if (IniTime(t) && CompareFileTime(&t, &g_iniTime) != 0) {
        g_iniTime = t;
        ReadSettings();
        Log("ini changed: re-read [Lighting] (debug %d, resolution %.2f, AO %.2f/%.2f yd, "
            "shadow %.2f/%.1f yd)", g_debug, g_resolution, g_aoStrength, g_aoRadius, g_shStrength,
            g_shLength);
    }
}

// ------------------------------------------------------------------ the pass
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
    for (DWORD s = 0; s < 2; ++s) {
        dev->SetSamplerState(s, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(s, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        dev->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    dev->SetVertexDeclaration(g_decl);
    dev->SetVertexShader(g_vs);
}

static void DrawFullScreen(IDirect3DDevice9* dev)
{
    static const float tri[3][4] = { { -1, -1, 0.5f, 1 }, { -1, 3, 0.5f, 1 }, { 3, -1, 0.5f, 1 } };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(tri[0]));
}

static void LogDiag(const char* tag, DWORD frame, const FrameDiag& f)
{
    LS_EVENT("  %s frame %lu: view fwd %.3f %.3f %.3f up %.3f %.3f %.3f t %.2f %.2f %.2f | at last world draw "
             "fwd %.3f %.3f %.3f t %.2f %.2f %.2f%s | camera pass %.2f %.2f %.2f draw %.2f %.2f %.2f shadow update "
             "%.2f %.2f %.2f", tag, frame, f.view[2], f.view[6], f.view[10], f.view[1], f.view[5], f.view[9],
             f.view[12], f.view[13], f.view[14], f.drawView[2], f.drawView[6], f.drawView[10], f.drawView[12],
             f.drawView[13], f.drawView[14], f.drawSeen ? "" : " (none)", f.camPass[0], f.camPass[1], f.camPass[2],
             f.camDraw[0], f.camDraw[1], f.camDraw[2], f.camShadow[0], f.camShadow[1], f.camShadow[2]);
    LS_EVENT("  %s frame %lu: cascades %.1f %.1f %.1f r %.1f / %.1f %.1f %.1f r %.1f; light %d, space 0 ok %d rel %d "
             "origin %.1f %.1f %.1f draws %u, space 1 ok %d rel %d origin %.1f %.1f %.1f draws %u; recorded %u (%u "
             "terrain, dynamic %u camera / %u scene, %u left out); depth A %.6f B %.6f; sun view %.3f %.3f %.3f", tag, frame, f.center[0][0], f.center[0][1],
             f.center[0][2], f.radius[0], f.center[1][0], f.center[1][1], f.center[1][2], f.radius[1], f.light,
             f.ok[0], f.rel[0], f.lsT[0][0], f.lsT[0][1], f.lsT[0][2], f.lsDraws[0], f.ok[1], f.rel[1], f.lsT[1][0],
             f.lsT[1][1], f.lsT[1][2], f.lsDraws[1], f.capDraws, f.rDraws, f.dyn[0], f.dyn[1], f.dynSkipped, f.depthA, f.depthB, f.sunV[0], f.sunV[1],
             f.sunV[2]);
}

// The counts of the frame this ring slot holds (issued kCountRing frames ago),
// compared with the frame before: a sharp change is logged, with the next frames.
static void HarvestCounts(int slot)
{
    if (!g_cqUsed[slot])
        return;
    g_cqUsed[slot] = false;
    double frac[kCountKinds];
    for (int k = 0; k < kCountKinds; ++k) {
        DWORD n = 0;
        if (!g_cq[k][slot] || g_cq[k][slot]->GetData(&n, sizeof(n), 0) != S_OK) {
            g_cqPrevOk = false;          // not ready: skip, and do not compare across the gap
            g_fdPrevOk = false;
            return;
        }
        frac[k] = g_cqTotal[slot][k] ? (double)n / g_cqTotal[slot][k] : 0.0;
    }
    bool jump = false;
    if (g_cqPrevOk)
        for (int k = 0; k < kCountKinds; ++k) {
            double a = g_cqPrev[k], b = frac[k], lo = a < b ? a : b, hi = a < b ? b : a;
            if (hi - lo > 0.03 && hi > lo * 1.5)
                jump = true;
        }
    if (jump || g_cqFollow > 0) {
        LS_EVENT("frame %lu: pixels darkened %.1f%% (was %.1f%%), contact-march hits %.1f%% (was %.1f%%), dark "
                 "occlusion %.1f%% (was %.1f%%)%s", g_cqFrame[slot], frac[2] * 100, g_cqPrev[2] * 100,
                 frac[0] * 100, g_cqPrev[0] * 100, frac[1] * 100, g_cqPrev[1] * 100, jump ? " JUMP" : "");
        if (jump) {
            if (g_fdPrevOk) LogDiag("before", g_fdPrevFrame, g_fdPrev);
            LogDiag("this", g_cqFrame[slot], g_fd[slot]);
        }
        g_cqFollow = jump ? 3 : g_cqFollow - 1;
    }
    g_fdPrev = g_fd[slot];
    g_fdPrevFrame = g_cqFrame[slot];
    g_fdPrevOk = true;
    memcpy(g_cqPrev, frac, sizeof(frac));
    memcpy(g_cqLast, frac, sizeof(frac));
    g_cqPrevOk = true;
    static DWORD said = 0;
    if (g_cqFrame[slot] - said >= 3600) {
        said = g_cqFrame[slot];
        Log("frame %lu: pixels darkened %.1f%%, contact-march hits %.1f%%, dark occlusion %.1f%% (GPU counts)",
            g_cqFrame[slot], frac[2] * 100, frac[0] * 100, frac[1] * 100);
    }
}

// The passes, given the frame's inputs: the shadow map (when recorded), the
// occlusion pass, the composite. depth is the bound depth surface (rebound at the
// end), rt the world's colour target. Everything else comes back from the state
// block. false = the pass objects could not be made.
// The frame's point lights, in this frame's view, nearest first. Drawn per
// screen tile (Forever caps lights per cluster, not per frame): each 64-px
// tile takes the lights whose sphere reaches it on screen, nearest first, at
// most PointLightMax; tiles in a row with the same lights share draws, 8
// lights a draw, scissored to the tiles and their lights. base = the
// composite's c0..c3.
struct PlUse { float v[3], r, col[3], start, order; };
enum { kPlUseCap = 128, kPlTile = 64, kPlTilesX = 96, kPlTilesY = 64 };
static int g_plLastUsed = 0, g_plLastDraws = 0, g_plLastTiles = 0;

// The light's sphere on screen (pixels), or the whole viewport when it reaches
// the near plane; empty (right <= left) when off screen.
static RECT PlScreenRect(const FrameInputs& in, const PlUse& u)
{
    const D3DVIEWPORT9& vp = in.vp;
    RECT full = { (LONG)vp.X, (LONG)vp.Y, (LONG)(vp.X + vp.Width), (LONG)(vp.Y + vp.Height) };
    if (u.v[2] - u.r < 0.2f) return full;
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (int c = 0; c < 8; ++c) {
        float px = u.v[0] + ((c & 1) ? u.r : -u.r), py = u.v[1] + ((c & 2) ? u.r : -u.r),
              pz = u.v[2] + ((c & 4) ? u.r : -u.r);
        float nx = px / pz * in.proj[0] + in.proj[8], ny = py / pz * in.proj[5] + in.proj[9];
        x0 = nx < x0 ? nx : x0; x1 = nx > x1 ? nx : x1;
        y0 = ny < y0 ? ny : y0; y1 = ny > y1 ? ny : y1;
    }
    RECT r;
    r.left   = (LONG)floorf((x0 * 0.5f + 0.5f) * vp.Width + vp.X);
    r.right  = (LONG)ceilf((x1 * 0.5f + 0.5f) * vp.Width + vp.X);
    r.top    = (LONG)floorf((0.5f - y1 * 0.5f) * vp.Height + vp.Y);
    r.bottom = (LONG)ceilf((0.5f - y0 * 0.5f) * vp.Height + vp.Y);
    if (r.left < full.left) r.left = full.left;
    if (r.top < full.top) r.top = full.top;
    if (r.right > full.right) r.right = full.right;
    if (r.bottom > full.bottom) r.bottom = full.bottom;
    return r;
}

// Into the list, nearest first (ties by the order lights came in); past the
// cap, the farthest goes.
static int PlInsert(PlUse* use, int n, int cap, const PlUse& u)
{
    int at = n < cap ? n++ : cap;
    if (at == cap) {
        if (u.order >= use[cap - 1].order) return n;
        at = cap - 1;
    }
    while (at > 0 && use[at - 1].order > u.order) { use[at] = use[at - 1]; --at; }
    use[at] = u;
    return n;
}

static int PlPrepare(const FrameInputs& in, PlUse* use, int cap)
{
    PlCollect();
    const float* M = in.viewToWorld;
    int n = 0;
    for (int i = 0; i < g_plCount; ++i) {
        const PlLight& h = g_pl[i];
        float d[3] = { h.w[0] - M[12], h.w[1] - M[13], h.w[2] - M[14] };
        PlUse u;
        for (int k = 0; k < 3; ++k)
            u.v[k] = d[0] * M[k * 4 + 0] + d[1] * M[k * 4 + 1] + d[2] * M[k * 4 + 2];
        u.r = h.end < g_plRadius ? h.end : g_plRadius;
        u.start = h.start < u.r * 0.95f ? h.start : u.r * 0.95f;
        if (!(u.r > 0.05f) || u.v[2] + u.r < 0.1f) continue;      // behind the camera
        float dist = sqrtf(u.v[0] * u.v[0] + u.v[1] * u.v[1] + u.v[2] * u.v[2]);
        if (dist - u.r > in.farLimit) continue;
        RECT rc = PlScreenRect(in, u);
        if (rc.right <= rc.left || rc.bottom <= rc.top) continue;  // off screen
        memcpy(u.col, h.col, 12);
        u.order = dist - u.r;
        n = PlInsert(use, n, cap, u);
    }
    return n;
}

// The previous frame's spell lights, in this frame's view, appended to the list.
static int SpPrepare(const FrameInputs& in, PlUse* use, int n, int cap)
{
    if (!g_spOn || !g_spOk) return n;
    const SpLight* list = g_spSm;
    int count = g_spSmN;
    const float* M = in.viewToWorld;
    for (int i = 0; i < count; ++i) {
        const SpLight& s = list[i];
        float d[3] = { s.w[0] - M[12], s.w[1] - M[13], s.w[2] - M[14] };
        PlUse u;
        for (int k = 0; k < 3; ++k)
            u.v[k] = d[0] * M[k * 4 + 0] + d[1] * M[k * 4 + 1] + d[2] * M[k * 4 + 2];
        u.r = s.r < g_plRadius ? s.r : g_plRadius;
        if (u.v[2] + u.r < 0.1f) continue;
        float dist = sqrtf(u.v[0] * u.v[0] + u.v[1] * u.v[1] + u.v[2] * u.v[2]);
        if (dist - u.r > in.farLimit) continue;
        float m = s.col[0] > s.col[1] ? s.col[0] : s.col[1];
        if (s.col[2] > m) m = s.col[2];
        if (!(m > 0.02f)) continue;
        memcpy(u.col, s.col, 12);
        u.start = 0.1f * u.r;          // a glow: full in its core, out to 0 at the radius
        u.order = dist - u.r;
        n = PlInsert(use, n, cap, u);
    }
    return n;
}

static void RenderPointLights(IDirect3DDevice9* dev, const FrameInputs& in, const float* base)
{
    g_plLastUsed = g_plLastDraws = g_plLastTiles = 0;
    g_spRefP0 = in.proj[0]; g_spRefP5 = in.proj[5];   // what spell lights count as the world camera
    if (!g_plOn || g_plMax <= 0 || !g_psPl || g_plStrength <= 0.0f)
        return;
    static PlUse use[kPlUseCap];
    static RECT rects[kPlUseCap];
    int n = SpPrepare(in, use, PlPrepare(in, use, kPlUseCap), kPlUseCap);
    g_plLastUsed = n;
    if (!n) return;
    // the frame's colour back to a surface colour: what the sun and sky light it with
    float lit = in.ambL + 0.5f * in.dirL;
    float toSurface = 1.0f / (lit > 0.25f ? lit : 0.25f);
    dev->SetPixelShader(g_psPl);
    dev->SetPixelShaderConstantF(0, base, 4);
    float head[4] = { 0, g_plStrength, toSurface, g_plDebug ? 1.0f : 0.0f };
    dev->SetPixelShaderConstantF(21, head, 1);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                D3DCOLORWRITEENABLE_BLUE);
    if (g_plDebug) {
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    } else {
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_DESTCOLOR);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
    }
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
    for (int i = 0; i < n; ++i) rects[i] = PlScreenRect(in, use[i]);
    const D3DVIEWPORT9& vp = in.vp;
    int tile = kPlTile;
    while (((int)vp.Width + tile - 1) / tile > kPlTilesX || ((int)vp.Height + tile - 1) / tile > kPlTilesY) tile *= 2;
    int tx = ((int)vp.Width + tile - 1) / tile, ty = ((int)vp.Height + tile - 1) / tile;
    int perTile = g_plMax < 32 ? g_plMax : 32;
    BYTE list[32], runList[32];
    int runN = 0, runX0 = 0;
    // one run: tiles runX0..x1 of row y with the same lights, drawn 8 a draw
    auto flush = [&](int y, int x1) {
        if (!runN) return;
        RECT rc = { (LONG)(vp.X + runX0 * tile), (LONG)(vp.Y + y * tile),
                    (LONG)(vp.X + (x1 + 1) * tile), (LONG)(vp.Y + (y + 1) * tile) };
        RECT lr = { 0x7FFFFFFF, 0x7FFFFFFF, -0x7FFFFFFF, -0x7FFFFFFF };
        for (int i = 0; i < runN; ++i) {
            const RECT& r = rects[runList[i]];
            if (r.left < lr.left) lr.left = r.left;
            if (r.top < lr.top) lr.top = r.top;
            if (r.right > lr.right) lr.right = r.right;
            if (r.bottom > lr.bottom) lr.bottom = r.bottom;
        }
        if (lr.left > rc.left) rc.left = lr.left;
        if (lr.top > rc.top) rc.top = lr.top;
        if (lr.right < rc.right) rc.right = lr.right;
        if (lr.bottom < rc.bottom) rc.bottom = lr.bottom;
        LONG vr = (LONG)(vp.X + vp.Width), vb = (LONG)(vp.Y + vp.Height);
        if (rc.right > vr) rc.right = vr;
        if (rc.bottom > vb) rc.bottom = vb;
        if (rc.right <= rc.left || rc.bottom <= rc.top) return;
        dev->SetScissorRect(&rc);
        for (int g = 0; g < runN; g += 8) {
            float pos[8][4] = {}, col[8][4] = {}, att[8][4] = {};
            for (int i = 0; i < 8 && g + i < runN; ++i) {
                const PlUse& u = use[runList[g + i]];
                pos[i][0] = u.v[0]; pos[i][1] = u.v[1]; pos[i][2] = u.v[2]; pos[i][3] = u.r;
                col[i][0] = u.col[0]; col[i][1] = u.col[1]; col[i][2] = u.col[2];
                att[i][0] = u.start; att[i][1] = u.r;
            }
            dev->SetPixelShaderConstantF(22, &pos[0][0], 8);
            dev->SetPixelShaderConstantF(30, &col[0][0], 8);
            dev->SetPixelShaderConstantF(38, &att[0][0], 8);
            DrawFullScreen(dev);
            ++g_plLastDraws;
            if (g_plDebug) break;      // the grey view shows each tile's nearest 8
        }
    };
    for (int y = 0; y < ty; ++y) {
        runN = 0;
        LONG t0 = (LONG)(vp.Y + y * tile), t1 = t0 + tile;
        for (int x = 0; x < tx; ++x) {
            LONG l0 = (LONG)(vp.X + x * tile), l1 = l0 + tile;
            int m = 0;
            for (int i = 0; i < n && m < perTile; ++i) {
                const RECT& r = rects[i];
                if (r.left < l1 && r.right > l0 && r.top < t1 && r.bottom > t0) list[m++] = (BYTE)i;
            }
            if (m) ++g_plLastTiles;
            if (m == runN && (m == 0 || memcmp(list, runList, m) == 0)) continue;   // the run goes on
            flush(y, x - 1);
            runN = m;
            memcpy(runList, list, m);
            runX0 = x;
        }
        flush(y, tx - 1);
    }
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    if (g_logLeft > 0 || (g_frameNo % 3600) == 0)
        Log("frame %lu: point lights: %d in the scene (%u grid, %u map, %u held, %u with a light block range), "
            "%d in view, %d tiles lit, %d draws; spell lights: %d last frame (%u emitters, %u lit, %u other camera, "
            "%u fills%s)",
            g_frameNo, g_plCount, g_plGrid, g_plMap, g_plHeld, g_plFromBlock, n, g_plLastTiles, g_plLastDraws,
            g_spSmN, g_spEmitters, g_spLit, g_spOtherCam, g_spFills, g_spOk ? "" : ", not hooked");
}

// ----------------------------------------- what atmosphere.cpp's volumes read
static LightingVolume g_vol;
static bool g_volReady = false;

static void PublishVolume(const FrameInputs& in, const Cascade* cas, bool map, int cascades, float split,
                          float distance)
{
    LightingVolume& v = g_vol;
    memset(&v, 0, sizeof(v));
    if (map && g_smTex && g_smW && g_smH) {
        v.atlas = g_smTex;
        for (int c = 0; c < 2; ++c) {
            const Cascade& k = cas[c < cascades ? c : 0];
            memcpy(v.rows[c][0], k.rowU, 16);
            memcpy(v.rows[c][1], k.rowV, 16);
            memcpy(v.rows[c][2], k.rowD, 16);
            v.bias[c] = k.biasDepth;
        }
        v.cascades = cascades;
        v.split = split;
        v.distance = distance;
        v.atlasW = (float)g_smW;
        v.atlasH = (float)g_smH;
    }
    // The glow and shafts aim at the sun you see and fade as it sets (full from
    // z 0.12, gone by z -0.05), not at the shadow light: that one stays high in
    // the sky all night (night shadows fall from it), so a glow aimed at it put a
    // second, fake sun in the night sky. Without the visible sun (offline tests),
    // the shadow light as before.
    float up;
    if (in.body) {
        memcpy(v.sunV, in.bodyV, 12);
        up = (in.bodyUp + 0.05f) * 6.0f;
    } else {
        memcpy(v.sunV, in.sunV, 12);
        up = in.sunW[2] * 5.0f;
    }
    // (read guarded: the offline tests run this pass with no client behind it)
    DWORD c = Readable((const void*)&kDirectColor, 4) ? kDirectColor : 0x00FFFFFF;
    v.sunCol[0] = ((c >> 16) & 255) / 255.0f; v.sunCol[1] = ((c >> 8) & 255) / 255.0f; v.sunCol[2] = (c & 255) / 255.0f;
    v.sunWeight = (up < 0 ? 0 : up > 1 ? 1 : up) * g_outdoor;
    if (g_plOn && g_plMax > 0) {
        PlUse use[16];
        int n = SpPrepare(in, use, PlPrepare(in, use, 16), 16);
        for (int i = 0; i < n; ++i) {
            memcpy(v.light[i].pos, use[i].v, 12);
            v.light[i].radius = use[i].r;
            for (int j = 0; j < 3; ++j) v.light[i].col[j] = use[i].col[j] * g_plStrength;
        }
        v.lights = n;
    }
    g_volReady = true;
}

bool Lighting_TakeVolume(LightingVolume& out)
{
    if (!g_volReady) return false;
    g_volReady = false;
    out = g_vol;
    return true;
}

// view -> atlas (u, v, depth) is affine: its inverse, as three rows taking
// (u, v, depth, 1) back to the view.
static bool RsmInverse(const Cascade& c, float (*out)[4])
{
    const float* r[3] = { c.rowU, c.rowV, c.rowD };
    double m[3][3], inv[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) m[i][j] = r[i][j];
    double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                 m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (!(fabs(det) > 1e-20)) return false;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            int a = (j + 1) % 3, b = (j + 2) % 3, ci = (i + 1) % 3, di = (i + 2) % 3;
            inv[i][j] = (m[a][ci] * m[b][di] - m[a][di] * m[b][ci]) / det;   // cofactor transpose
        }
    for (int i = 0; i < 3; ++i) {
        double t = 0;
        for (int j = 0; j < 3; ++j) { out[i][j] = (float)inv[i][j]; t += inv[i][j] * r[j][3]; }
        out[i][3] = (float)-t;
    }
    return true;
}

// The bounce light: copy the frame as it stands (shadows and lamps in it) at the
// pass-1 size, gather from the copy, add the filtered result to the frame. Runs
// inside the pass: constants c0..c9 are pass 1's, depth is in sampler 0.
static void RenderBounceLight(IDirect3DDevice9* dev, const FrameInputs& in, IDirect3DSurface9* rt,
                              const Cascade& near0, bool map)
{
    if (!g_giOn || g_giStrength <= 0 || g_giOff || g_debug)
        return;
    D3DSURFACE_DESC rd = {};
    rt->GetDesc(&rd);
    if (g_giTex && (g_giW != g_lowW || g_giH != g_lowH || g_giFormat != rd.Format)) {
        RELEASE(g_giSrcSurf); RELEASE(g_giSrcTex); RELEASE(g_giSurf); RELEASE(g_giTex);
    }
    if (!g_giTex) {
        g_giW = g_lowW; g_giH = g_lowH; g_giFormat = rd.Format;
        if ((!g_psGI && FAILED(dev->CreatePixelShader((const DWORD*)kLightingGI, &g_psGI))) ||
            (!g_psGIC && FAILED(dev->CreatePixelShader((const DWORD*)kLightingGIComposite, &g_psGIC))) ||
            FAILED(dev->CreateTexture(g_giW, g_giH, 1, D3DUSAGE_RENDERTARGET, rd.Format, D3DPOOL_DEFAULT,
                                      &g_giSrcTex, NULL)) ||
            FAILED(g_giSrcTex->GetSurfaceLevel(0, &g_giSrcSurf)) ||
            FAILED(dev->CreateTexture(g_giW, g_giH, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT,
                                      &g_giTex, NULL)) ||
            FAILED(g_giTex->GetSurfaceLevel(0, &g_giSurf))) {
            RELEASE(g_giSrcSurf); RELEASE(g_giSrcTex); RELEASE(g_giSurf); RELEASE(g_giTex);
            g_giOff = true;
            Log("bounce light: could not create its %ux%u targets; off", g_giW, g_giH);
            return;
        }
    }
    dev->SetTexture(1, NULL);
    if (FAILED(dev->StretchRect(rt, NULL, g_giSrcSurf, NULL, D3DTEXF_LINEAR))) {
        g_giOff = true;
        Log("bounce light: the frame (format %d, multisample %d) cannot be copied; off", (int)rd.Format,
            (int)rd.MultiSampleType);
        return;
    }
    // a surface's colour is the frame's over the light it got
    float lit = in.ambL + 0.5f * in.dirL;
    const float cgi[4] = { g_giRadius, (float)g_giSamples, g_giStrength / (lit > 0.35f ? lit : 0.35f),
                           (float)g_giDebug };
    // what a surface of albedo GIClamp shows in full sun: brighter samples glow
    float full = in.ambL + in.dirL;
    const float cgiCap[4] = { g_giClamp * (full > 0.35f ? full : 0.35f), 0, 0, 0 };
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderTarget(0, g_giSurf);
    D3DVIEWPORT9 lowVp = { 0, 0, g_giW, g_giH, 0.0f, 1.0f };
    dev->SetViewport(&lowVp);
    dev->SetTexture(1, g_giSrcTex);
    dev->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetPixelShader(g_psGI);
    dev->SetPixelShaderConstantF(52, cgi, 1);
    dev->SetPixelShaderConstantF(54, cgiCap, 1);
    // off-screen bounce: the near cascade read back as a reflective shadow map
    // (sampler 2 still holds the atlas from pass 2)
    float rsm[5][4] = {};
    if (g_giOffscreen && map && in.shadowW > 0 && g_shStrength > 0 && RsmInverse(near0, rsm + 1)) {
        float sun = in.shadowW / g_shStrength;            // the sun's height and outdoors, without the shadow strength
        rsm[0][0] = 1.0f;
        rsm[0][1] = (float)(g_giSamples / 2 > 4 ? g_giSamples / 2 : 4);
        bool rgb = in.dirRgb[0] + in.dirRgb[1] + in.dirRgb[2] > 0.001f;
        for (int k = 0; k < 3; ++k)
            rsm[4][k] = (rgb ? in.dirRgb[k] : in.dirL) * sun * kRsmAlbedo;
        rsm[4][3] = in.ambL * kRsmAlbedo;
    }
    dev->SetPixelShaderConstantF(55, &rsm[0][0], 5);
    DrawFullScreen(dev);

    dev->SetRenderTarget(0, rt);
    D3DVIEWPORT9 worldVp = in.vp;
    worldVp.MinZ = 0.0f;
    worldVp.MaxZ = 1.0f;
    dev->SetViewport(&worldVp);
    dev->SetTexture(1, g_giTex);
    dev->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetPixelShader(g_psGIC);
    if (!g_giDebug) {
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_DESTCOLOR);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
    }
    DrawFullScreen(dev);
}

static bool RenderLighting(IDirect3DDevice9* dev, IDirect3DSurface9* depth, IDirect3DTexture9* depthTex,
                           const D3DSURFACE_DESC& dd, IDirect3DSurface9* rt, const FrameInputs& in)
{
    g_capturing = false;               // the rest of the frame is not needed
    if (!EnsureObjects(dev, dd.Width, dd.Height))
        return false;
    g_inPass = true;
    g_state->Capture();

    // pass 0: the sun shadow map
    int cascades = g_smCascades;
    Cascade cas[2] = {};
    float split = 0, distance = 0;
    LARGE_INTEGER t0, t1, freq;
    QueryPerformanceCounter(&t0);
    bool fitted = SM_ON && g_smHooked && in.shadowW > 0 && BuildCascades(in, cas, cascades, split, distance);
    Cascade lcas[2] = {};
    bool live = fitted && g_smTex && g_smH == (UINT)g_smSize && LightMapLive(cascades) &&
                LightCascades(in, lcas, cascades);
    g_lastLive = live;
    g_lastLiveTerrain = g_terrDraws;
    bool map;
    if (live) {
        map = true;                    // drawn as the game drew; nothing to replay
        g_lastReplayDraws = g_terrDraws * cascades;
        for (int c = 0; c < cascades; ++c) g_lastReplayDraws += g_ls[c].draws;
    } else {
        map = fitted && g_capDraws > 0 && RenderShadowMap(dev, in, cas, cascades);
    }
    const Cascade* use = live ? lcas : cas;
    PublishVolume(in, use, map, cascades, split, distance);
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&freq);
    // frames that lose casters from the sun's side, with the reason
    if (fitted && map && g_shOk) {
        if (!LightCastersCover()) {
            LS_EVENT("frame %lu: casters from the camera only (%s%s%s)", g_frameNo, g_lsSkip,
                     g_ls[0].bad ? ", cascade 0 refused" : "", g_ls[1].bad ? ", cascade 1 refused" : "");
        } else {
            for (int c = 0; c < cascades; ++c) {
                const LightSpace& ls = g_ls[c];
                if (ls.otherProj || ls.otherLayout)
                    LS_EVENT("frame %lu: cascade %d left out %u draws with another projection, %u with another "
                             "shader (kept %u)", g_frameNo, c, ls.otherProj, ls.otherLayout, ls.draws);
                double d[3], along = 0, t2 = 0;
                for (int k = 0; k < 3; ++k) {
                    d[k] = cas[c].centerW[k] - ls.center[k];
                    along += d[k] * -in.sunW[k];
                    t2 += in.sunW[k] * in.sunW[k];
                }
                double lat2 = 0;
                for (int k = 0; k < 3; ++k) {
                    double q = d[k] - along * -in.sunW[k] / (t2 > 0 ? t2 : 1);
                    lat2 += q * q;
                }
                double need = sqrt(lat2) + cas[c].radius;
                if (need > ls.extent)
                    LS_EVENT("frame %lu: cascade %d reaches %.1f yd from the box centre we asked for, the box is "
                             "%.1f: casters at its edge may be missing (centre moved %.1f yd)", g_frameNo, c, need,
                             ls.extent, sqrt(lat2));
                if (g_lsLastDraws[c] > 20 && ls.draws * 10 < g_lsLastDraws[c] * 6)
                    LS_EVENT("frame %lu: cascade %d got %u draws, %u the frame before (%u calls)", g_frameNo, c,
                             ls.draws, g_lsLastDraws[c], ls.calls);
                g_lsLastDraws[c] = ls.draws;
            }
        }
    }
    // next frame's request to the game's shadow scene
    bool g_prevCasOkBefore = g_prevCasOk;
    g_prevCasOk = fitted;
    if (fitted) {
        g_prevCasCount = cascades;
        for (int i = 0; i < cascades; ++i) {
            float sh[3] = { cas[i].centerW[0] - g_prevCenter[i][0], cas[i].centerW[1] - g_prevCenter[i][1],
                            cas[i].centerW[2] - g_prevCenter[i][2] };
            float shift = g_prevCasOkBefore ? sqrtf(sh[0] * sh[0] + sh[1] * sh[1] + sh[2] * sh[2]) : 0.0f;
            g_prevShift[i] = shift < 200.0f ? shift : 200.0f;
            memcpy(g_prevCenter[i], cas[i].centerW, sizeof(g_prevCenter[i]));
            g_prevRad[i] = cas[i].radius;
        }
        for (int k = 0; k < 3; ++k) {
            g_prevCam[k] = in.viewToWorld[12 + k];
            g_prevTravel[k] = -in.sunW[k];
        }
    }
    if (g_logLeft > 0 || (g_frameNo % 3600) == 0) {
        if (live)
            Log("frame %lu: shadow map drawn as the game drew: %u + %u scene draws, %u terrain draws",
                g_frameNo, g_ls[0].draws, g_ls[1].draws, g_terrDraws);
        else
            Log("frame %lu: shadow map replayed (the game's scene did not draw it: %s); draws reading a dynamic "
                "buffer %u of the camera's, %u of the scene's (%s)", g_frameNo, g_lsSkip, g_capDyn[0], g_capDyn[1],
                g_smDynamic ? "replayed" : "left out");
        Log("frame %lu: shadow map %s: %u draws recorded (%u model/building, %u terrain; %u other projection, "
            "%u FVF), %u replayed in %.2f ms CPU, log %lu KB%s; cascades %.1f / %.1f yd radius, split %.0f, "
            "distance %.0f; shaders seen %u/%u/%u (none/model/terrain)",
            g_frameNo, map ? "on" : "off", g_capDraws, g_capByLayout[kLayoutT], g_capByLayout[kLayoutR],
            g_capSkipProj, g_capSkipFvf, g_lastReplayDraws,
            (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart, (unsigned long)(g_capLen >> 10),
            g_capOverflow ? " (overflowed)" : "", cas[0].radius, cas[1].radius, split, distance,
            g_vsClassified[0], g_vsClassified[1], g_vsClassified[2]);
        Log("frame %lu: casters from the sun's side %s: cascade 0 %u of %u draws (%u alpha-tested, %u other "
            "shader, %u other projection, %u additive)%s, cascade 1 %u of %u (%u, %u, %u, %u)%s; %u clears swallowed",
            g_frameNo, !g_shOk ? "unavailable" : LightCastersCover() ? "in use" : g_lsSkip,
            g_ls[0].draws, g_ls[0].calls, g_ls[0].alpha, g_ls[0].otherLayout, g_ls[0].otherProj, g_ls[0].glow,
            g_ls[0].bad ? " REFUSED" : "", g_ls[1].draws, g_ls[1].calls, g_ls[1].alpha, g_ls[1].otherLayout,
            g_ls[1].otherProj, g_ls[1].glow, g_ls[1].bad ? " REFUSED" : "", g_lsClears);
    }

    const float c[20][4] = {
        { (float)dd.Width, (float)dd.Height, 1.0f / dd.Width, 1.0f / dd.Height },
        { (float)in.vp.X, (float)in.vp.Y, (float)in.vp.Width, (float)in.vp.Height },
        { in.proj[0], in.proj[5], in.proj[8], in.proj[9] },
        { in.depthA, in.depthB, in.farLimit, (float)g_lowW / dd.Width },
        { in.sunV[0], in.sunV[1], in.sunV[2], in.shadowW },
        { g_aoRadius, g_optAO ? g_aoStrength : 0.0f,
          // the march: short with the map. Without it the whole shadow only when
          // the game draws none of its own: with the map off its shadows are back
          // (StockShadows), and a long screen-space shadow on top of them gave
          // the player two (owner, 12-19, ini ShadowMap = 0). Contact only then,
          // or nothing.
          map ? (g_optContact ? g_contactLength : 0.0f)
              : (g_optSun && !StockShadowsDrawing()) ? g_shLength
              : g_optContact ? g_contactLength : 0.0f,
          g_shThickness },
        { g_aoFadeStart, g_aoFadeEnd, g_shFadeStart, g_shFadeEnd },
        { in.ambL, in.dirL, (float)g_debug, (float)(g_frameNo & 63) },
        { (float)g_lowW, (float)g_lowH, 1.0f / g_lowW, 1.0f / g_lowH },
        { (float)g_aoSamples, (float)g_shSteps, g_normalBias, g_normalSmooth },
        { use[0].rowU[0], use[0].rowU[1], use[0].rowU[2], use[0].rowU[3] },
        { use[0].rowV[0], use[0].rowV[1], use[0].rowV[2], use[0].rowV[3] },
        { use[0].rowD[0], use[0].rowD[1], use[0].rowD[2], use[0].rowD[3] },
        { use[1].rowU[0], use[1].rowU[1], use[1].rowU[2], use[1].rowU[3] },
        { use[1].rowV[0], use[1].rowV[1], use[1].rowV[2], use[1].rowV[3] },
        { use[1].rowD[0], use[1].rowD[1], use[1].rowD[2], use[1].rowD[3] },
        { split, distance, distance * 0.85f, map ? 1.0f : 0.0f },
        { (float)g_smW, (float)g_smH, g_smW ? 1.0f / g_smW : 0.0f, g_smH ? 1.0f / g_smH : 0.0f },
        { use[0].texelYards, use[1].texelYards, use[0].biasDepth, use[1].biasDepth },
        { g_smNormalOffset, (float)cascades, split * (1.0f - g_smBlend), g_smSize * 0.1f },
    };

    // the far map, in this frame's view (on only when this frame drew into it)
    bool farMap = map && g_farDistance > 0 && g_farState == 1 && g_farDraws > 0 && g_farTex;
    float farC[6][4] = {
        { (float)g_softTaps, g_softRadius, g_softSun, 0.0f },
        { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 },
        { 0, 0, 1, 0 },
        { 0, 0, 0, 0 },
    };
    if (farMap) {
        double hs = 0.5 * g_farW;
        for (int j = 0; j < 4; ++j) {
            double col[3];
            for (int k = 0; k < 3; ++k) {
                double v = 0;
                for (int i = 0; i < 4; ++i) v += (double)in.viewToWorld[j * 4 + i] * g_farCas.w[i * 4 + k];
                col[k] = v;
            }
            farC[1][j] = (float)(col[0] * hs + (j == 3 ? hs : 0));
            farC[2][j] = (float)(-col[1] * hs + (j == 3 ? hs : 0));
            farC[3][j] = (float)col[2];
        }
        float reach = g_farDistance < in.farLimit ? g_farDistance : in.farLimit;
        farC[4][0] = 1.0f; farC[4][1] = reach; farC[4][2] = (float)g_farW; farC[4][3] = g_farCas.biasDepth;
        farC[5][0] = g_farCas.texelYards;
    }
    // the game's fog, every frame: what the composite darkens and what point and
    // bounce light add are held to the surface's share of a fogged pixel (FogShare)
    {
        float fogStart = 0, fogEnd = 0;
        if (g_readFog) g_readFog(fogStart, fogEnd);
        farC[5][1] = fogStart; farC[5][2] = fogEnd;
    }
    if (g_logLeft > 0 || (g_frameNo % 3600) == 0)
        Log("frame %lu: shadow quality %d: far map %s (%u draws, to %.0f yd, fog %.0f..%.0f)", g_frameNo,
            g_smQuality, farMap ? "on" : "off", g_farDraws, farC[4][1], farC[5][1], farC[5][2]);

    // pass 1: occlusion + contact shadow into the small target
    dev->SetDepthStencilSurface(NULL);
    dev->SetRenderTarget(0, g_lowSurf);
    D3DVIEWPORT9 lowVp = { 0, 0, g_lowW, g_lowH, 0.0f, 1.0f };
    dev->SetViewport(&lowVp);
    SetPassStates(dev);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetTexture(0, depthTex);
    dev->SetTexture(1, NULL);
    dev->SetTexture(2, NULL);
    dev->SetPixelShader(g_psOcc);
    dev->SetPixelShaderConstantF(0, &c[0][0], 10);
    DrawFullScreen(dev);

    // count pass-1 texels (colour writes off, into the frame's target, which
    // is at least as large): contact-march hits, dark occlusion
    int slot = g_cqSlot;
    bool counting = !g_cqOff && g_cq[0][0] && g_psCount;
    if (counting) {
        HarvestCounts(slot);
        g_cqFrame[slot] = g_frameNo;
        FrameDiag& f = g_fd[slot];
        memset(&f, 0, sizeof(f));
        for (int j = 0; j < 3; ++j)
            for (int i = 0; i < 3; ++i)
                f.view[i * 4 + j] = in.viewToWorld[j * 4 + i];      // back to the view's own rows
        for (int i = 0; i < 3; ++i) f.view[12 + i] = 0;
        memcpy(f.drawView, g_drawView, sizeof(f.drawView));
        f.drawSeen = g_drawSeen ? 1 : 0;
        memcpy(f.camPass, in.viewToWorld + 12, 12);
        memcpy(f.camDraw, g_drawCam, 12);
        memcpy(f.camShadow, g_shadowCam, 12);
        for (int c = 0; c < 2; ++c) {
            memcpy(f.center[c], cas[c].centerW, 12);
            f.radius[c] = cas[c].radius;
            f.ok[c] = g_ls[c].ok ? 1 : 0;
            f.rel[c] = g_ls[c].relative;
            for (int i = 0; i < 3; ++i) f.lsT[c][i] = (float)g_ls[c].toWorld[12 + i];
            f.lsDraws[c] = g_ls[c].draws;
        }
        f.capDraws = g_capDraws;
        f.rDraws = g_capByLayout[kLayoutR];
        f.dyn[0] = g_capDyn[0]; f.dyn[1] = g_capDyn[1]; f.dynSkipped = g_dynSkipped;
        f.depthA = in.depthA; f.depthB = in.depthB;
        memcpy(f.sunV, in.sunV, 12);
        f.light = LightCastersCover() ? 1 : 0;
        g_drawSeen = false;
        dev->SetRenderTarget(0, rt);
        dev->SetViewport(&lowVp);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
        dev->SetTexture(1, g_lowTex);
        dev->SetPixelShader(g_psCount);
        static const float sel[2][4] = { { 0, 1, 0, 0.5f }, { 1, 0, 0, 0.7f } };
        for (int k = 0; k < 2; ++k) {
            dev->SetPixelShaderConstantF(20, sel[k], 1);
            g_cq[k][slot]->Issue(D3DISSUE_BEGIN);
            DrawFullScreen(dev);
            g_cq[k][slot]->Issue(D3DISSUE_END);
            g_cqTotal[slot][k] = g_lowW * g_lowH;
        }
    }

    // pass 2: filter, shadow-map lookup, multiply into the frame
    dev->SetRenderTarget(0, rt);
    D3DVIEWPORT9 worldVp = in.vp;
    worldVp.MinZ = 0.0f;
    worldVp.MaxZ = 1.0f;
    dev->SetViewport(&worldVp);
    dev->SetTexture(1, g_lowTex);
    if (map) {
        dev->SetTexture(2, g_smTex);
        dev->SetSamplerState(2, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(2, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(2, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        dev->SetSamplerState(2, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(2, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(2, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    if (farMap) {
        dev->SetTexture(3, g_farTex);
        dev->SetSamplerState(3, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(3, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(3, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        dev->SetSamplerState(3, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(3, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(3, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    dev->SetPixelShader(g_psCmp);
    dev->SetPixelShaderConstantF(0, &c[0][0], 20);
    dev->SetPixelShaderConstantF(46, &farC[0][0], 6);
    // the shade's colour: shadow takes the direct light away per channel, so shade is
    // the ambient's hue, as in WoW Forever (docs/FOREVER_SUN_SHADOWS.md). w = 0: the
    // grey luminance ratio from cLight.
    {
        bool rgb = in.dirRgb[0] + in.dirRgb[1] + in.dirRgb[2] > 0.001f;
        float shade[2][4] = { { in.ambRgb[0], in.ambRgb[1], in.ambRgb[2], rgb ? 1.0f : 0.0f },
                              { in.dirRgb[0], in.dirRgb[1], in.dirRgb[2], 0.0f } };
        dev->SetPixelShaderConstantF(60, &shade[0][0], 2);
    }
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                D3DCOLORWRITEENABLE_BLUE);
    if (g_debug) {
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    } else {
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
    }
    if (counting) g_cq[2][slot]->Issue(D3DISSUE_BEGIN);
    DrawFullScreen(dev);
    if (counting) {
        g_cq[2][slot]->Issue(D3DISSUE_END);
        g_cqTotal[slot][2] = in.vp.Width * in.vp.Height;
        g_cqUsed[slot] = !g_debug;     // the debug views write every pixel
        if (g_debug) g_cqPrevOk = false;
        g_cqSlot = (slot + 1) % kCountRing;
    }

    // the texture normal maps' G-buffer (normalmaps.cpp), for passes 3 and 4's normals
    float gbc[4] = {};
    IDirect3DTexture9* gbuf = NormalMaps_GBufferInfo(dd.Width, dd.Height, gbc);
    dev->SetPixelShaderConstantF(53, gbc, 1);
    if (gbuf) {
        dev->SetTexture(7, gbuf);
        dev->SetSamplerState(7, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(7, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(7, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        dev->SetSamplerState(7, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(7, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(7, D3DSAMP_SRGBTEXTURE, FALSE);
    }

    // pass 3: point lights (the state of pass 2 stands: viewport, depth in s0)
    RenderPointLights(dev, in, &c[0][0]);

    // pass 4: bounce light, gathered from the frame with all of the above in it
    RenderBounceLight(dev, in, rt, use[0], map);
    if (gbuf) dev->SetTexture(7, NULL);

    // put everything back
    dev->SetTexture(0, NULL);
    dev->SetTexture(1, NULL);
    dev->SetTexture(2, NULL);
    dev->SetTexture(3, NULL);
    dev->SetDepthStencilSurface(depth);
    g_state->Apply();
    g_inPass = false;
    // the state block put the device back without our hooks seeing it
    IDirect3DVertexShader9* vs = NULL;
    if (SUCCEEDED(dev->GetVertexShader(&vs))) {
        g_curVs = vs;
        VsSlot* s = vs ? VsFind(vs, false) : NULL;
        g_curLayout = s ? s->layout : kLayoutNone;
        if (vs) vs->Release();
    }
    DropRecording();
    return true;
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
            Log("the bound depth buffer is not readable (format 0x%08X, %ux%u, multisample %d): lighting "
                "stays off. Needs gxApi d3d9, no multisampling and INTZ support.",
                (unsigned)dd.Format, dd.Width, dd.Height, (int)dd.MultiSampleType);
        g_saidNoDepth = true;
        depth->Release();
        return;
    }

    D3DVIEWPORT9 vp;
    float view[16], proj[16];
    if (FAILED(dev->GetViewport(&vp)) || !vp.Width || !vp.Height || !ReadMatrices(gx, view, proj)) {
        depthTex->Release();
        depth->Release();
        return;
    }
    float range[2];
    memcpy(range, gx + kGx_DepthRange, sizeof(range));
    if (Finite(range, 2) && range[0] >= 0.0f && range[1] <= 1.0f && range[1] - range[0] > 0.01f) {
        vp.MinZ = range[0];
        vp.MaxZ = range[1];
    }
    float ext = vp.MaxZ - vp.MinZ;
    if (!(ext > 0.01f)) { vp.MinZ = 0.0f; ext = 1.0f; }
    float depthA = vp.MinZ + ext * (1.0f + proj[10]) * 0.5f;
    float depthB = ext * proj[14] * 0.5f;

    float farLimit = 1e5f;
    BYTE* wf = kWorldFrame;
    if (wf) {
        float fc = *(float*)(wf + kWf_FarClip);
        if (_finite(fc) && fc > 10.0f)
            farLimit = fc * 0.98f;
    }

    // Sun: against the client's own shadow-casting direction, steepened the way
    // the client's model shadows steepen it (0x7BB570: z' = max(5 z, -1.2), then
    // normalised), so our shadows lie exactly under the stock ones instead of
    // stretching three times as far. sunElev keeps the raw height for the
    // dusk fade.
    float sunW[3] = { 0, 0, 0 };
    float sunElev = 0.0f;
    BYTE* li = kLightInfo;
    if (li) {
        const float* l = (const float*)(li + kLight_Dir);
        float len = sqrtf(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
        if (_finite(len) && len > 1e-4f) {
            sunElev = -l[2] / len;
            float d[3] = { l[0] / len, l[1] / len, l[2] / len * 5.0f };
            if (d[2] < -1.2f) d[2] = -1.2f;
            float dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            for (int i = 0; i < 3; ++i) sunW[i] = -d[i] / dl;
        }
    }
    float sunV[3];
    for (int j = 0; j < 3; ++j)
        sunV[j] = sunW[0] * view[0 * 4 + j] + sunW[1] * view[1 * 4 + j] + sunW[2] * view[2 * 4 + j];
    float sl = sqrtf(sunV[0] * sunV[0] + sunV[1] * sunV[1] + sunV[2] * sunV[2]);
    if (sl > 1e-4f) for (int j = 0; j < 3; ++j) sunV[j] /= sl;

    bool outdoors = true;
    PlayerOutdoors(outdoors);
    float target = (outdoors || g_indoorShadows) ? 1.0f : 0.0f;
    g_outdoor += (target - g_outdoor) * 0.1f;
    if (g_lastOutdoor >= 0 && g_lastOutdoor != (outdoors ? 1 : 0))
        LS_EVENT("frame %lu: the player is now %s: sun shadows fade %s", g_frameNo, outdoors ? "outdoors" : "indoors",
                 (outdoors || g_indoorShadows) ? "in" : "out");
    g_lastOutdoor = outdoors ? 1 : 0;
    float sunUp = sunElev * 5.0f;
    sunUp = sunUp < 0 ? 0 : sunUp > 1 ? 1 : sunUp;
    float ambL = Luminance(kAmbientColor), dirL = Luminance(kDirectColor);
    float shadowW = (sl > 1e-4f && dirL > 0.01f && (g_optSun || g_optContact)) ? g_shStrength * sunUp * g_outdoor : 0.0f;
    {
        // a frame whose light differs sharply from the last one (the whole scene dims)
        DWORD ambC = kAmbientColor, dirC = kDirectColor;
        if (g_prevShadowW >= 0) {
            float pa = Luminance(g_prevAmbC), pd = Luminance(g_prevDirC);
            float turn = sunV[0] * g_prevSunV[0] + sunV[1] * g_prevSunV[1] + sunV[2] * g_prevSunV[2];
            bool jump = fabsf(ambL - pa) > 0.06f * (pa > 0.05f ? pa : 0.05f) ||
                        fabsf(dirL - pd) > 0.06f * (pd > 0.05f ? pd : 0.05f) ||
                        fabsf(shadowW - g_prevShadowW) > 0.03f;
            bool moved = g_colSunSeen && (g_colSun[0][0] != g_colSun[2][0] || g_colSun[0][1] != g_colSun[2][1] ||
                                          g_colSun[2][0] != ambC || g_colSun[2][1] != dirC);
            if (jump || moved)
                LS_EVENT("frame %lu: light ambient %08X (%.3f) direct %08X (%.3f) shadow weight %.2f, the frame "
                         "before %08X %08X %.2f; around the shadow scene %08X/%08X -> %08X/%08X -> %08X/%08X%s; "
                         "outdoors %d (%.2f), sun turned %.2f deg",
                         g_frameNo, ambC, ambL, dirC, dirL, shadowW, g_prevAmbC, g_prevDirC, g_prevShadowW,
                         g_colSun[0][0], g_colSun[0][1], g_colSun[1][0], g_colSun[1][1], g_colSun[2][0],
                         g_colSun[2][1], g_colSunSeen ? "" : " (not run)", outdoors ? 1 : 0, g_outdoor,
                         acosf(turn > 1 ? 1 : turn < -1 ? -1 : turn) * 57.2958f);
        }
        g_prevAmbC = ambC; g_prevDirC = dirC; g_prevShadowW = shadowW;
        memcpy(g_prevSunV, sunV, sizeof(g_prevSunV));
        g_colSunSeen = false;
    }

    if (g_logLeft > 0) {
        --g_logLeft;
        float sky[3] = { kSunPosition[0] - kSkyCenter[0], kSunPosition[1] - kSkyCenter[1],
                         kSunPosition[2] - kSkyCenter[2] };
        float skyLen = sqrtf(sky[0] * sky[0] + sky[1] * sky[1] + sky[2] * sky[2]);
        if (skyLen > 1e-4f) for (int i = 0; i < 3; ++i) sky[i] /= skyLen;
        Log("frame %lu: depth %ux%u, viewport %lu,%lu %lux%lu z %.3f..%.3f, proj p0 %.4f p5 %.4f p8 %.4f "
            "p9 %.4f p10 %.5f p14 %.4f -> A %.6f B %.6f, far %.0f",
            g_frameNo, dd.Width, dd.Height, vp.X, vp.Y, vp.Width, vp.Height, vp.MinZ, vp.MaxZ,
            proj[0], proj[5], proj[8], proj[9], proj[10], proj[14], depthA, depthB, farLimit);
        Log("frame %lu: view r0 %.3f %.3f %.3f  r1 %.3f %.3f %.3f  r2 %.3f %.3f %.3f  t %.1f %.1f %.1f; "
            "sun world %.3f %.3f %.3f (visible sun %.3f %.3f %.3f) view %.3f %.3f %.3f; ambient %.3f "
            "direct %.3f; outdoors %d; shadow weight %.2f",
            g_frameNo, view[0], view[1], view[2], view[4], view[5], view[6], view[8], view[9], view[10],
            view[12], view[13], view[14], sunW[0], sunW[1], sunW[2], sky[0], sky[1], sky[2],
            sunV[0], sunV[1], sunV[2],
            ambL, dirL, outdoors ? 1 : 0, shadowW);
    }

    IDirect3DSurface9* rt = NULL;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) {
        depthTex->Release();
        depth->Release();
        return;
    }

    FrameInputs in = {};
    in.vp = vp;
    memcpy(in.proj, proj, sizeof(in.proj));
    // view -> world: the rigid inverse; the client draws camera-relative (no
    // translation in its view), so the camera position puts the frame in the world
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i)
            in.viewToWorld[j * 4 + i] = view[i * 4 + j];
    for (int i = 0; i < 3; ++i)
        in.viewToWorld[12 + i] = -(view[12] * view[i * 4 + 0] + view[13] * view[i * 4 + 1] +
                                   view[14] * view[i * 4 + 2]);
    in.viewToWorld[15] = 1;
    if (fabsf(view[12]) + fabsf(view[13]) + fabsf(view[14]) < 1.0f && Finite(kCameraPos, 3))
        for (int i = 0; i < 3; ++i) in.viewToWorld[12 + i] += kCameraPos[i];
    in.depthA = depthA; in.depthB = depthB; in.farLimit = farLimit;
    memcpy(in.sunW, sunW, sizeof(in.sunW));
    memcpy(in.sunV, sunV, sizeof(in.sunV));
    in.shadowW = shadowW; in.ambL = ambL; in.dirL = dirL;
    // the visible sun disc, for the volumetric glow (PublishVolume)
    if (Readable(kSunPosition, 12) && Readable(kSkyCenter, 12)) {
        float b[3] = { kSunPosition[0] - kSkyCenter[0], kSunPosition[1] - kSkyCenter[1],
                       kSunPosition[2] - kSkyCenter[2] };
        float bl = sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
        if (_finite(bl) && bl > 1e-3f) {
            for (int i = 0; i < 3; ++i) b[i] /= bl;
            float bv[3];
            for (int j = 0; j < 3; ++j)
                bv[j] = b[0] * view[0 * 4 + j] + b[1] * view[1 * 4 + j] + b[2] * view[2 * 4 + j];
            float bvl = sqrtf(bv[0] * bv[0] + bv[1] * bv[1] + bv[2] * bv[2]);
            if (bvl > 1e-4f) {
                in.body = true;
                for (int j = 0; j < 3; ++j) in.bodyV[j] = bv[j] / bvl;
                in.bodyUp = b[2];
            }
        }
    }
    for (int k = 0; k < 3; ++k) in.dirRgb[k] = (float)((kDirectColor >> (16 - 8 * k)) & 0xFF) / 255.0f;
    for (int k = 0; k < 3; ++k) in.ambRgb[k] = (float)((kAmbientColor >> (16 - 8 * k)) & 0xFF) / 255.0f;

    if (!RenderLighting(dev, depth, depthTex, dd, rt, in)) {
        Log("could not create the pass objects; lighting off");
        g_failed = true;
    }
    rt->Release();
    depthTex->Release();
    depth->Release();
}

static void __cdecl Lighting_Frame()
{
    if (g_failed) {
        StockShadows(false);           // a fault must not leave the player with no shadows at all
        return;
    }
    ++g_frameNo;
    g_volReady = false;                // last frame's volume inputs are stale
    __try {
        PollControls();
        StockShadows(g_active && SM_ON && g_smHooked && g_ownDepth &&
                     !(g_layoutBad[kLayoutT] && g_layoutBad[kLayoutR]));
        if (!g_active || (!g_optAO && !g_optSun && !g_optContact && !(g_plOn && g_plMax > 0)))
            return;
        BYTE* gx = kGxDevice;
        if (!gx)
            return;
        IDirect3DDevice9* dev = *(IDirect3DDevice9**)(gx + kGx_D3DDevice);
        if (!dev)
            return;
        if (dev != g_dev) {
            // A device we did not create (d3d9ex, or created before us): forget
            // the old objects (their device is gone) and watch its Reset.
            g_lowTex = NULL; g_lowSurf = NULL; g_state = NULL;
            g_decl = NULL; g_vs = NULL; g_psOcc = NULL; g_psCmp = NULL; g_psCount = NULL; g_psPl = NULL;
            memset(g_cq, 0, sizeof(g_cq));
            memset(g_cqUsed, 0, sizeof(g_cqUsed));
            g_lowW = g_lowH = 0;
            g_dev = dev;
            HookReset(dev);
            if (g_failed)
                return;
        }
        if (dev->TestCooperativeLevel() != D3D_OK)
            return;
        FrameCheck_Enter(dev, kFcLighting);
        RunPass(dev);
        FrameCheck_Leave(dev, kFcLighting);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
        Log("fault 0x%08lX in the lighting pass: off for this session", GetExceptionCode());
    }
}

// Replaces `call 0x780640` at 0x4F9138: our pass, then the original (which only
// loads eax). Every register the caller may hold is kept.
static __declspec(naked) void FrameThunk()
{
    __asm {
        pushad
        pushfd
        call Lighting_Frame
        popfd
        popad
        jmp dword ptr [g_frameOrig]
    }
}

// ------------------------------------------------------- ground clutter order
// The world orchestrator draws the ground clutter (grass, 0x77F010 -> 0x7984A0,
// called at 0x4F9154) AFTER the frame hook at 0x4F9138, between two render-list
// calls (0x681BA0 / 0x682960) that do not feed it: so the grass came after every
// Centurion pass, unshadowed, unlit by lamps and drawn over the sun shafts and
// the height fog. With the graphics on, ClutterThunk, installed last and so the
// outermost on the 0x4F9138 chain, draws it first and the stock call at 0x4F9154
// is skipped for that frame. (The clutter pushes and pops its own render states
// and reads the camera from 0xCD8F5C, which is already set here.)
static const DWORD kSiteClutter   = 0x004F9154;   // call 0x77F010
static const DWORD kClutterDraw   = 0x0077F010;   // jmp 0x7984A0
static DWORD g_clutterNext = 0;                   // what 0x4F9138 called before us
static bool  g_clutterDone = false;               // drawn early this frame
static bool  g_clutterFault = false;

static void __cdecl ClutterEarly()
{
    g_clutterDone = false;
    if (g_clutterFault || !g_active || g_failed)
        return;
    g_inClutter = true;
    __try {
        ((void(__cdecl*)())kClutterDraw)();
        g_clutterDone = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_clutterFault = true;
        Log("fault 0x%08lX drawing the ground clutter early: stock order for this session", GetExceptionCode());
    }
    g_inClutter = false;
}

static __declspec(naked) void ClutterThunk()
{
    __asm {
        pushad
        pushfd
        call ClutterEarly
        popfd
        popad
        jmp dword ptr [g_clutterNext]
    }
}

// Replaces the stock clutter call at 0x4F9154: nothing when it was drawn early.
static void __cdecl ClutterLate()
{
    if (g_clutterDone) {
        g_clutterDone = false;
        return;
    }
    ((void(__cdecl*)())kClutterDraw)();
}

void Lighting_InstallClutterOrder()
{
    if (!g_installed)
        return;
    if (!CallTargets(kSiteClutter, kClutterDraw) || !Readable((void*)kSiteFrame, 5) || *(BYTE*)kSiteFrame != 0xE8) {
        Log("ground clutter: 0x%08X is not the stock call; it stays after the passes", kSiteClutter);
        return;
    }
    g_clutterNext = kSiteFrame + 5 + *(LONG*)(kSiteFrame + 1);
    if (!WriteCall(kSiteClutter, (void*)&ClutterLate) || !WriteCall(kSiteFrame, (void*)&ClutterThunk)) {
        Log("ground clutter: could not write the call sites");
        return;
    }
    Log("ground clutter drawn ahead of the passes (0x%08X chain next 0x%08lX)", kSiteFrame, g_clutterNext);
}

// ------------------------------------------------------------------- install
void Lighting_Install()
{
    if (!g_hooks) {
        Log("off ([Lighting] Hooks = 0): the renderer is left stock");
        return;
    }
    if (!Sig(kCreateDeviceCtxAt, kCreateDeviceCtx, sizeof(kCreateDeviceCtx), "CreateDevice call") ||
        !Sig(kFrameTarget, kFrameTargetSig, sizeof(kFrameTargetSig), "camera position getter") ||
        !Sig(kLightDirReadAt, kLightDirReadSig, sizeof(kLightDirReadSig), "shadow direction read") ||
        !Sig(kGetActiveGuid, kGetActiveGuidSig, sizeof(kGetActiveGuidSig), "active player guid") ||
        !Sig(kObjectPtr, kObjectPtrSig, sizeof(kObjectPtrSig), "ObjectPtr") ||
        !Sig(kUnitOutdoors, kUnitOutdoorsSig, sizeof(kUnitOutdoorsSig), "unit outdoors"))
        return;
    if (!CallTargets(kSiteFrame, kFrameTarget)) {
        Log("disabled: 0x%08X is not the stock call (another patch?)", kSiteFrame);
        return;
    }
    if (!WriteCall(kSiteCreateDevice, (void*)&CreateDeviceHook) ||
        !WriteCall(kSiteFrame, (void*)&FrameThunk)) {
        Log("disabled: could not write the call sites");
        return;
    }
    g_installed = true;
    g_cvarOk = Sig(kCVarRegister, kCVarRegisterSig, sizeof(kCVarRegisterSig), "CVar::Register") &&
               Sig(kCVarLookup, kCVarLookupSig, sizeof(kCVarLookupSig), "CVar lookup");
    g_stockOk = Sig(kSetShadowQuality, kSetShadowQualitySig, sizeof(kSetShadowQualitySig),
                    "shadow quality setter");
    // the game's shadow scene (casters from the sun's side); without it the
    // camera's own draws are the casters
    g_shOk = Sig(kSunShadows, kSunShadowsSig, sizeof(kSunShadowsSig), "shadow update") &&
             Sig(kGxClear, kGxClearSig, sizeof(kGxClearSig), "gx clear") &&
             Sig(kShEmpty, kShEmptySig, sizeof(kShEmptySig), "shadow map clear") &&
             Sig(kShCtxInit, kShCtxInitSig, sizeof(kShCtxInitSig), "shadow scene init") &&
             Sig(kShFrustum, kShFrustumSig, sizeof(kShFrustumSig), "frustum from view") &&
             Sig(kGxGetTarget, kGxGetTargetSig, sizeof(kGxGetTargetSig), "gx render target") &&
             CallTargets(kSiteSunShadows, kSunShadows) && CallTargets(kSiteShClear, kGxClear) &&
             CallTargets(kSiteShEmpty, kShEmpty);
    if (g_shOk)
        g_shOk = WriteCall(kSiteShClear, (void*)&ShClearStub) && WriteCall(kSiteShEmpty, (void*)&ShEmptyStub) &&
                 WriteCall(kSiteSunShadows, (void*)&SunShadowsHook);
    if (!g_shOk)
        Log("the game's shadow scene is not hooked: casters come from the camera's own draws");
    // terrain from the sun's side (the client's terrain box query)
    g_terrOk = g_shOk && Sig(kTerrQuery, kTerrQuerySig, sizeof(kTerrQuerySig), "terrain box query");
    // spell and fire light from glowing particles (both call sites, or neither)
    g_spOk = Sig(kEmitterDraw, kEmitterDrawSig, sizeof(kEmitterDrawSig), "particle emitter draw") &&
             CallTargets(kSiteEmitBatch, kEmitterDraw) && CallTargets(kSiteEmitOwn, kEmitterDraw) &&
             CallTargets(kSiteEmitFill, kEmitterFill);
    if (g_spOk)
        g_spOk = WriteCall(kSiteEmitFill, (void*)&EmitterFillHook) &&
                 WriteCall(kSiteEmitBatch, (void*)&EmitterDrawHook) && WriteCall(kSiteEmitOwn, (void*)&EmitterDrawHook);
    if (!g_spOk)
        Log("the particle emitter draw is not hooked: no spell or fire light from particles");
    PlInstall();                        // point lights from the scene
    Log("installed (graphics %s): resolution %.2f, AO %.2f x %.2f yd (%d samples), shadow %.2f x %.1f yd "
        "(%d steps, %.1f yd thick), debug %d; switch = %s",
        g_active ? "on" : "off", g_resolution, g_aoStrength, g_aoRadius, g_aoSamples, g_shStrength, g_shLength,
        g_shSteps, g_shThickness, g_debug, g_cvarOk ? kCVarName : "ini only");
}
