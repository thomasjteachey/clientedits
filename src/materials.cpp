// materials.cpp - per-pixel material lighting for the 3.3.5a world (the WoW
// Forever "material detail" look, phase 1): surface detail and a specular
// sheen on terrain, buildings (WMOs) and models (M2s). [Materials]; the "Surface
// detail" controls on Video Options > Centurion Graphics > World
// (framexml/CenturionWorld.lua), under the centurionGraphics master switch.
//
// WHAT IT DOES
//   Once a frame, after the solid world is drawn (terrain, WMOs, opaque M2s)
//   and before lighting.cpp's occlusion / shadow pass, the water and the
//   particles: the world viewport of the frame is copied, then one full-screen
//   pass (materials_shaders.hlsl PS_Material) re-shades every world pixel:
//     - a geometric normal from the INTZ depth (one-sided steps, so edges never
//       mix two surfaces);
//     - height from luma: log(luma) of the frame's own colour, so the game's
//       smooth lighting drops out and the texture's detail is left; bumped
//       normal by surface-gradient bump mapping (heights in yards, so the
//       bumps keep their size at any resolution and distance);
//     - diffuse: the pixel scaled by (amb + dir N'.L) / (amb + dir N.L): the
//       game's own per-vertex light is kept, only the detail's light and shade
//       is added, a flat texture is untouched;
//     - specular: normalised Blinn-Phong + Schlick Fresnel on the bumped
//       normal, in the direct light's colour; roughness from the detail's local
//       contrast.
//   Running before lighting.cpp's pass means its shadows and occlusion darken
//   the sheen with everything else. Outdoors by day the light is the sun;
//   indoors, at night and under the horizon it turns to a soft light from
//   above (half the ambient colour, a quarter of the sheen), so the detail stays
//   readable inside buildings.
//   This is done in screen space on purpose (phase 1): it needs no texture or
//   shader of the game's to change and costs one pass. Per-asset normal maps
//   (phase 2) need the game's world shaders swapped and a second texture per
//   batch: see docs/MATERIAL_LIGHTING_RE.md.
//
// WOW.EXE 3.3.5a 12340 ADDRESSES (as lighting.cpp / atmosphere.cpp read them)
//   0x004F9138  the world frame hook site (`call 0x780640` originally, now
//               lighting's or atmosphere's thunk): we chain onto whatever it
//               calls, run our pass FIRST, then jump on to it.
//   [0xC5DF88]  CGxDevice: +0x397C device, +0xF80 depth range, +0xF88
//               projection, +0x1AF8 / +0x1B00 view stack (fallbacks 0xADF5E8 /
//               0xADF628).
//   [0xCE04A8]+0x7C  the direction the client's shadows are cast along (light
//               travel, z < 0 by day): the sun / moon we light by.
//   0x00D38BD4 / 0x00D38BD8  the current ambient / direct light colour.
//   [0xB7436C]+0xB14  the world frame's far clip.
//   0x004D3790 / 0x004D4DB0 / 0x0071B7F0  the player's outdoors test.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "materials.h"
#include "materials_shaders.h"
#include "gfxoptions.h"
#include "framecheck.h"
#include "normalmaps.h"

// ------------------------------------------------------------------ client ABI
static const DWORD kSiteFrame        = 0x004F9138;
static const DWORD kFrameStock       = 0x00780640;
static const DWORD kGetActiveGuid      = 0x004D3790;
static const BYTE  kGetActiveGuidSig[] = { 0x64, 0x8B, 0x0D, 0x2C, 0x00, 0x00, 0x00, 0xA1 };
static const DWORD kObjectPtr          = 0x004D4DB0;
static const BYTE  kObjectPtrSig[]     = { 0x55, 0x8B, 0xEC, 0x64, 0x8B, 0x0D, 0x2C };
static const DWORD kUnitOutdoors       = 0x0071B7F0;
static const BYTE  kUnitOutdoorsSig[]  = { 0x8B, 0x89, 0xB8, 0x00, 0x00, 0x00, 0x51, 0xE8 };
static const DWORD kTypeMaskPlayer     = 0x10;
static const DWORD kLightDirReadAt     = 0x007BB576;
static const BYTE  kLightDirReadSig[]  = { 0xA1, 0xA8, 0x04, 0xCE, 0x00, 0xD9, 0xEE, 0x8B, 0x48, 0x7C };
static const DWORD kCVarLookup       = 0x00767460;
static const BYTE  kCVarLookupSig[]  = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x85, 0xC0 };
static const int   kCVarValue        = 0x28;
static const char  kCVarMaster[]     = "centurionGraphics";
#define kGxDevice      (*(BYTE**)0x00C5DF88)
#define kViewGlobal    ((const float*)0x00ADF5E8)
#define kProjGlobal    ((const float*)0x00ADF628)
#define kWorldFrame    (*(BYTE**)0x00B7436C)
#define kLightInfo     (*(BYTE**)0x00CE04A8)
#define kAmbientColor  (*(const DWORD*)0x00D38BD4)
#define kDirectColor   (*(const DWORD*)0x00D38BD8)
static const DWORD kGx_D3DDevice   = 0x397C;
static const DWORD kGx_DepthRange  = 0xF80;
static const DWORD kGx_Projection  = 0xF88;
static const DWORD kGx_ViewIndex   = 0x1AF8;
static const DWORD kGx_ViewBase    = 0x1B00;
static const DWORD kGx_ViewStride  = 64;
static const DWORD kGx_ViewDepth   = 64;
static const DWORD kWf_FarClip     = 0xB14;
static const DWORD kLight_Dir      = 0x7C;
static const int   kVtReset        = 16;
static const D3DFORMAT kIntz       = (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z');
static const GUID kIidTexture = { 0x85c31227, 0x3de5, 0x4f00, { 0x9b, 0x3a, 0xf1, 0x1a, 0xc3, 0x8c, 0x18, 0xb5 } };
typedef UINT64 (__cdecl*    GetActiveGuid_t)();
typedef void*  (__cdecl*    ObjectPtr_t)(DWORD lo, DWORD hi, DWORD mask, const char* file, int line);
typedef bool   (__fastcall* UnitOutdoors_t)(void* unit, void* unused);
typedef void*  (__cdecl*    CVarLookup_t)(const char* name);
typedef HRESULT (__stdcall* Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

// --------------------------------------------------------------- settings
static int   g_hooks      = 1;         // [Materials] Hooks: 0 = never touch the renderer
static int   g_master     = 0;         // [Lighting] Enabled until the CVar is there
static int   g_on         = 1;         // [Materials] Enabled (centurionMaterials)
static float g_bumps      = 1.0f;      // [Materials] Bumps (the page's slider, 0..2)
static float g_shine      = 1.0f;      // [Materials] Shine (the page's slider, 0..2)
static float g_bumpScale  = 0.025f;    // yards of height per unit of log luma, at Bumps 1
static float g_roughScale = 6.0f;      // local contrast (log luma) -> roughness
static float g_maxGain    = 1.6f;      // the most the detail brightens (and 1/x darkens) a pixel
static float g_fadeStart  = 40.0f;     // detail and sheen full up to here (yards)
static float g_fadeEnd    = 120.0f;    // ...and gone from here
static int   g_debug      = 0;         // 1 bumped normal, 2 sheen only, 3 roughness, 4 G-buffer
// phase 2: texture normal maps (normalmaps.cpp)
static const int g_maps   = 1;         // always on with Surface detail (owner, 2026-12-20): no box, no ini key
static int   g_unitBumps  = 0;         // [Materials] ModelBumps: bumps on characters and creatures too
static int   g_mapFiles   = 1;         // [Materials] NormalMapFiles: read <texture>_n.blp from the MPQs
static int   g_mapGen     = 1;         // [Materials] GenerateMaps: else make one from the diffuse
static float g_mapStrength = 1.0f;     // [Materials] MapStrength, times Bumps
static float g_genStrength = 1.5f;     // [Materials] GenStrength: generated slope per unit log luma
static int   g_genPerFrame = 4;        // [Materials] GenPerFrame: maps made at most per frame
static int   g_genMaxSize  = 512;      // [Materials] GenMaxSize: generated maps at most this big
static float g_mapFadeStart = 80.0f;   // [Materials] MapFadeStart / MapFadeEnd (yards)
static float g_mapFadeEnd   = 250.0f;
static char  g_dir[MAX_PATH];
static char  g_ini[MAX_PATH];
static FILETIME g_iniTime;

// ------------------------------------------------------------------ state
static bool  g_installed = false;
static bool  g_failed    = false;
static bool  g_active    = false;      // centurionGraphics
static bool  g_cvarOk    = false;
static bool  g_outdoorOk = false;
static bool  g_lightOk   = false;
static DWORD g_nextPoll  = 0, g_nextIni = 0;
static DWORD g_frameNext = 0;          // what 0x4F9138 called before us
static DWORD g_frame     = 0;
static DWORD g_drawn     = 0;
static bool  g_saidNoDepth = false, g_saidRun = false, g_saidSize = false;
static float g_outdoor   = 1.0f;

static IDirect3DDevice9*            g_dev      = NULL;
static IDirect3DVertexDeclaration9* g_decl     = NULL;
static IDirect3DVertexShader9*      g_vs       = NULL;
static IDirect3DPixelShader9*       g_ps       = NULL;
static IDirect3DTexture9*           g_copyTex  = NULL;   // the frame's colour, as drawn so far
static IDirect3DSurface9*           g_copySurf = NULL;
static UINT                         g_copyW = 0, g_copyH = 0;
static D3DFORMAT                    g_copyFmt = D3DFMT_UNKNOWN;
static IDirect3DStateBlock9*        g_state    = NULL;
static Reset_t                      g_realReset = NULL;

// ------------------------------------------------------------------- helpers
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
    int len = _snprintf_s(line, sizeof(line), _TRUNCATE, "[materials pid%lu] %s\r\n", GetCurrentProcessId(), msg);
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
    GetPrivateProfileStringA("Materials", key, d, buf, sizeof(buf), g_ini);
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
    g_on         = GetPrivateProfileIntA("Materials", "Enabled", 0, g_ini) != 0;
    g_bumps      = IniFloat("Bumps", 0.4f, 0.0f, 2.0f);
    g_shine      = IniFloat("Shine", 0.45f, 0.0f, 2.0f);
    g_bumpScale  = IniFloat("BumpScale", 0.025f, 0.0f, 1.0f);
    g_roughScale = IniFloat("RoughScale", 6.0f, 0.0f, 100.0f);
    g_maxGain    = IniFloat("MaxGain", 1.6f, 1.0f, 4.0f);
    g_fadeStart  = IniFloat("FadeStart", 40.0f, 0.0f, 2000.0f);
    g_fadeEnd    = IniFloat("FadeEnd", 120.0f, 1.0f, 3000.0f);
    if (g_fadeEnd < g_fadeStart + 1.0f) g_fadeEnd = g_fadeStart + 1.0f;
    g_debug      = GetPrivateProfileIntA("Materials", "Debug", 0, g_ini);
    g_mapFiles    = GetPrivateProfileIntA("Materials", "NormalMapFiles", 1, g_ini) != 0;
    g_unitBumps   = GetPrivateProfileIntA("Materials", "ModelBumps", 0, g_ini) != 0;
    g_mapGen      = GetPrivateProfileIntA("Materials", "GenerateMaps", 1, g_ini) != 0;
    g_mapStrength = IniFloat("MapStrength", 1.0f, 0.0f, 8.0f);
    g_genStrength = IniFloat("GenStrength", 1.5f, 0.0f, 16.0f);
    g_genPerFrame = (int)IniFloat("GenPerFrame", 4.0f, 0.0f, 64.0f);
    g_genMaxSize  = (int)IniFloat("GenMaxSize", 512.0f, 16.0f, 512.0f);
    g_mapFadeStart = IniFloat("MapFadeStart", 80.0f, 0.0f, 2000.0f);
    g_mapFadeEnd   = IniFloat("MapFadeEnd", 250.0f, 1.0f, 3000.0f);
    if (g_mapFadeEnd < g_mapFadeStart + 1.0f) g_mapFadeEnd = g_mapFadeStart + 1.0f;
}

// What normalmaps.cpp does this frame: only while this pass runs (it reads the G-buffer).
static void ConfigureMaps(bool passOn)
{
    NormalMapSettings m;
    m.on = passOn && g_maps && g_bumps > 0.0f && !g_failed;
    m.loadFiles = g_mapFiles != 0;
    m.generate = g_mapGen != 0;
    m.genStrength = g_genStrength;
    m.roughScale = g_roughScale;
    m.perFrame = g_genPerFrame;
    m.maxSize = g_genMaxSize;
    m.mapScale = g_bumps * g_mapStrength;
    m.fadeStart = g_mapFadeStart;
    m.fadeEnd = g_mapFadeEnd;
    m.unitBumps = g_unitBumps != 0;
    NormalMaps_Configure(m);
}

void Materials_LoadSettings(const char* dir)
{
    strcpy_s(g_dir, sizeof(g_dir), dir ? dir : "");
    _snprintf_s(g_ini, sizeof(g_ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);
    g_hooks  = GetPrivateProfileIntA("Materials", "Hooks", 1, g_ini);
    g_master = GetPrivateProfileIntA("Lighting", "Enabled", 1, g_ini);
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
    RELEASE(g_copySurf);
    RELEASE(g_copyTex);
    RELEASE(g_state);
    g_copyW = g_copyH = 0;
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

static bool EnsureObjects(IDirect3DDevice9* dev, UINT w, UINT h, D3DFORMAT fmt)
{
    if (dev != g_dev) {
        // a new device: the old objects died with the old one
        g_copyTex = NULL; g_copySurf = NULL; g_state = NULL; g_decl = NULL; g_vs = NULL; g_ps = NULL;
        g_copyW = g_copyH = 0;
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
            FAILED(dev->CreateVertexShader((const DWORD*)kMaterialsVS, &g_vs)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kMaterialsPS, &g_ps))) {
            Log("creating the shaders failed (needs shader model 3): off");
            RELEASE(g_decl); RELEASE(g_vs); RELEASE(g_ps);
            g_failed = true;
            return false;
        }
    }
    if (g_copyTex && (g_copyW != w || g_copyH != h || g_copyFmt != fmt)) {
        RELEASE(g_copySurf); RELEASE(g_copyTex);
    }
    if (!g_copyTex) {
        if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, fmt, D3DPOOL_DEFAULT, &g_copyTex, NULL)) ||
            FAILED(g_copyTex->GetSurfaceLevel(0, &g_copySurf))) {
            RELEASE(g_copyTex);
            Log("no %ux%u colour copy in format %u: off", w, h, (unsigned)fmt);
            g_failed = true;
            return false;
        }
        g_copyW = w; g_copyH = h; g_copyFmt = fmt;
    }
    if (!g_state && FAILED(dev->CreateStateBlock(D3DSBT_ALL, &g_state)))
        return false;
    return true;
}

// ------------------------------------------------------------ the pass
struct MatInputs {
    D3DVIEWPORT9 vp;                   // the world viewport
    float proj[16];                    // the client's GL-style projection (rows)
    float depthA, depthB, farLimit;
    float lightV[3];                   // toward the light, view
    float lightCol[3];                 // its colour
    float ambCol[3];                   // the ambient colour
    float specWeight;                  // 0..1: the sheen (sun by day outdoors 1, the soft light above 0.25)
};

static float Lum(const float* c) { return c[0] * 0.299f + c[1] * 0.587f + c[2] * 0.114f; }

static bool RenderMaterials(IDirect3DDevice9* dev, IDirect3DSurface9* depth, IDirect3DTexture9* depthTex,
                            const D3DSURFACE_DESC& dd, IDirect3DSurface9* rt, const MatInputs& in)
{
    D3DSURFACE_DESC rd = {};
    rt->GetDesc(&rd);
    if (rd.Width != dd.Width || rd.Height != dd.Height) {
        if (!g_saidSize)
            Log("the render target %ux%u is not the depth's %ux%u: skipped", rd.Width, rd.Height, dd.Width, dd.Height);
        g_saidSize = true;
        return true;
    }
    if (!EnsureObjects(dev, rd.Width, rd.Height, rd.Format))
        return false;

    RECT r = { (LONG)in.vp.X, (LONG)in.vp.Y, (LONG)(in.vp.X + in.vp.Width), (LONG)(in.vp.Y + in.vp.Height) };
    if (r.right > (LONG)rd.Width) r.right = rd.Width;
    if (r.bottom > (LONG)rd.Height) r.bottom = rd.Height;
    if (r.right <= r.left || r.bottom <= r.top)
        return true;
    if (FAILED(dev->StretchRect(rt, &r, g_copySurf, &r, D3DTEXF_POINT))) {
        Log("could not copy the frame: off");
        g_failed = true;
        return false;
    }

    g_state->Capture();
    dev->SetDepthStencilSurface(NULL);           // never sample the bound depth buffer
    dev->SetRenderTarget(0, rt);
    dev->SetViewport(&in.vp);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0x7);   // keep the frame's alpha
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
    dev->SetPixelShader(g_ps);
    dev->SetTexture(0, depthTex);
    dev->SetTexture(1, g_copyTex);
    IDirect3DTexture9* gbuf = NormalMaps_GBuffer(dd.Width, dd.Height);
    if (gbuf) {
        dev->SetSamplerState(2, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(2, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(2, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        dev->SetSamplerState(2, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(2, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(2, D3DSAMP_SRGBTEXTURE, FALSE);
        dev->SetTexture(2, gbuf);
    }

    float c[10][4] = {
        { (float)in.vp.X, (float)in.vp.Y, (float)in.vp.Width, (float)in.vp.Height },
        { 1.0f / dd.Width, 1.0f / dd.Height, 0, 0 },
        { in.proj[0], in.proj[5], in.proj[8], in.proj[9] },
        { in.depthA, in.depthB, in.farLimit, 0 },
        { in.lightV[0], in.lightV[1], in.lightV[2], in.specWeight },
        { in.lightCol[0], in.lightCol[1], in.lightCol[2], Lum(in.lightCol) },
        { in.ambCol[0], in.ambCol[1], in.ambCol[2], Lum(in.ambCol) },
        { g_bumpScale * g_bumps, g_shine, g_fadeStart, 1.0f / (g_fadeEnd - g_fadeStart) },
        { g_roughScale, g_maxGain, (float)g_debug, 0 },
        { gbuf ? 1.0f : 0.0f, g_bumps * g_mapStrength, g_mapFadeStart, 1.0f / (g_mapFadeEnd - g_mapFadeStart) },
    };
    dev->SetPixelShaderConstantF(0, c[0], 10);
    static const float tri[3][4] = { { -1, -1, 0.5f, 1 }, { -1, 3, 0.5f, 1 }, { 3, -1, 0.5f, 1 } };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(tri[0]));

    dev->SetTexture(0, NULL);
    dev->SetTexture(1, NULL);
    if (gbuf) dev->SetTexture(2, NULL);
    dev->SetDepthStencilSurface(depth);
    g_state->Apply();
    // set the game's shaders again through the device hooks, so their trackers match
    IDirect3DVertexShader9* vs = NULL;
    if (SUCCEEDED(dev->GetVertexShader(&vs))) { dev->SetVertexShader(vs); if (vs) vs->Release(); }
    IDirect3DPixelShader9* ps = NULL;
    if (SUCCEEDED(dev->GetPixelShader(&ps))) { dev->SetPixelShader(ps); if (ps) ps->Release(); }
    ++g_drawn;
    return true;
}

// ------------------------------------------------------------- frame inputs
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

static void Colour(DWORD c, float* out)
{
    out[0] = ((c >> 16) & 0xFF) / 255.0f;
    out[1] = ((c >> 8) & 0xFF) / 255.0f;
    out[2] = (c & 0xFF) / 255.0f;
}

// The light the detail is shown by: the sun (or moon) outdoors while it is up,
// a soft light from straight above otherwise, blended by w.
static void PickLight(const float* view, float outdoor, MatInputs& in, float& sunElev)
{
    float sunW[3] = { 0, 0, 1 };
    sunElev = 0.0f;
    BYTE* li = g_lightOk ? kLightInfo : NULL;
    if (li && Readable(li + kLight_Dir, 12)) {
        const float* l = (const float*)(li + kLight_Dir);
        float len = sqrtf(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
        if (_finite(len) && len > 1e-4f) {
            sunElev = -l[2] / len;
            for (int i = 0; i < 3; ++i) sunW[i] = -l[i] / len;
        }
    }
    float up = sunElev * 5.0f;
    up = up < 0 ? 0 : up > 1 ? 1 : up;
    float w = up * outdoor;
    float amb[3], dir[3];
    Colour(kAmbientColor, amb);
    Colour(kDirectColor, dir);
    float lw[3];
    for (int i = 0; i < 3; ++i) lw[i] = sunW[i] * w + (i == 2 ? 1.0f : 0.0f) * (1.0f - w);
    float ll = sqrtf(lw[0] * lw[0] + lw[1] * lw[1] + lw[2] * lw[2]);
    if (ll < 1e-4f) { lw[0] = 0; lw[1] = 0; lw[2] = 1; ll = 1; }
    for (int j = 0; j < 3; ++j)
        in.lightV[j] = (lw[0] * view[0 * 4 + j] + lw[1] * view[1 * 4 + j] + lw[2] * view[2 * 4 + j]) / ll;
    float vl = sqrtf(in.lightV[0] * in.lightV[0] + in.lightV[1] * in.lightV[1] + in.lightV[2] * in.lightV[2]);
    if (vl > 1e-4f) for (int j = 0; j < 3; ++j) in.lightV[j] /= vl;
    for (int i = 0; i < 3; ++i) {
        in.lightCol[i] = dir[i] * w + amb[i] * 0.5f * (1.0f - w);
        in.ambCol[i] = amb[i];
    }
    in.specWeight = 0.25f + 0.75f * w;
}

static void Poll()
{
    DWORD now = GetTickCount();
    if ((int)(now - g_nextPoll) >= 0) {
        g_nextPoll = now + 250;
        if (g_cvarOk) {
            BYTE* cv = (BYTE*)((CVarLookup_t)kCVarLookup)(kCVarMaster);
            const char* v = cv ? *(const char**)(cv + kCVarValue) : NULL;
            if (v && *v) {
                bool on = atoi(v) != 0;
                if (on != g_active) {
                    g_active = on;
                    Log("%s = %s: surface detail %s", kCVarMaster, v, on && g_on ? "on" : "off");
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
            int on = g_on;
            float bumps = g_bumps, shine = g_shine;
            ReadSettings();
            if (on != g_on || bumps != g_bumps || shine != g_shine)
                Log("ini changed: Enabled %d, Bumps %.2f, Shine %.2f", g_on, g_bumps, g_shine);
            if (!g_on) ReleaseFrameObjects();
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
            Log("the bound depth buffer is not readable (format 0x%08X): surface detail stays off "
                "(needs [Lighting] Hooks = 1, gxApi d3d9, no multisampling)", (unsigned)dd.Format);
        g_saidNoDepth = true;
        depth->Release();
        return;
    }
    D3DVIEWPORT9 vp;
    float view[16], proj[16];
    IDirect3DSurface9* rt = NULL;
    if (FAILED(dev->GetViewport(&vp)) || !vp.Width || !vp.Height || !ReadMatrices(gx, view, proj) ||
        FAILED(dev->GetRenderTarget(0, &rt)) || !rt) {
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

    MatInputs in = {};
    in.vp = vp;
    memcpy(in.proj, proj, sizeof(in.proj));
    in.depthA = vp.MinZ + ext * (1.0f + proj[10]) * 0.5f;
    in.depthB = ext * proj[14] * 0.5f;
    in.farLimit = 1e5f;
    BYTE* wf = kWorldFrame;
    if (wf && Readable(wf + kWf_FarClip, 4)) {
        float fc = *(float*)(wf + kWf_FarClip);
        if (_finite(fc) && fc > 10.0f) in.farLimit = fc * 0.98f;
    }
    bool outdoors = true;
    PlayerOutdoors(outdoors);
    g_outdoor += ((outdoors ? 1.0f : 0.0f) - g_outdoor) * 0.1f;
    float sunElev = 0;
    PickLight(view, g_outdoor, in, sunElev);

    if (!RenderMaterials(dev, depth, depthTex, dd, rt, in)) {
        if (!g_failed) Log("could not create the pass objects this frame");
    } else if (!g_saidRun) {
        g_saidRun = true;
        Log("first frame: %ux%u, viewport %lu,%lu %lux%lu, bumps %.2f (%.4f yd), shine %.2f, fade %.0f..%.0f yd; "
            "light view %.2f %.2f %.2f colour %.2f %.2f %.2f, ambient %.2f %.2f %.2f, sun elevation %.2f, "
            "outdoors %d, sheen weight %.2f, debug %d", dd.Width, dd.Height, vp.X, vp.Y, vp.Width, vp.Height,
            g_bumps, g_bumpScale * g_bumps, g_shine, g_fadeStart, g_fadeEnd, in.lightV[0], in.lightV[1],
            in.lightV[2], in.lightCol[0], in.lightCol[1], in.lightCol[2], in.ambCol[0], in.ambCol[1], in.ambCol[2],
            sunElev, outdoors ? 1 : 0, in.specWeight, g_debug);
    }
    if (g_frame % 3600 == 0)
        Log("frame %lu: drawn %lu frames; sun elevation %.2f, outdoors %.2f, sheen weight %.2f", g_frame, g_drawn,
            sunElev, g_outdoor, in.specWeight);
    rt->Release();
    depthTex->Release();
    depth->Release();
}

static void __cdecl Materials_Frame()
{
    ++g_frame;
    if (g_failed) { ConfigureMaps(false); NormalMaps_EndWorld(); return; }
    __try {
        GfxOptions_Poll();             // the page -> the ini (rate-limited; also from lighting / postfx)
        Poll();
        bool run = g_active && g_on && (g_bumps > 0.0f || g_shine > 0.0f || g_debug);
        ConfigureMaps(run);
        if (run) {
            BYTE* gx = kGxDevice;
            IDirect3DDevice9* dev = gx ? *(IDirect3DDevice9**)(gx + kGx_D3DDevice) : NULL;
            if (dev && dev->TestCooperativeLevel() == D3D_OK) {
                FrameCheck_Enter(dev, kFcMaterials);
                RunPass(dev);
                FrameCheck_Leave(dev, kFcMaterials);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
        ConfigureMaps(false);
        Log("fault 0x%08lX in the pass: surface detail off for this session", GetExceptionCode());
    }
    NormalMaps_EndWorld();             // the G-buffer is read: no world draw writes it again this frame
}

// Replaces the call at 0x4F9138 (another module's thunk, or `call 0x780640`):
// our pass first, then on to it (it returns eax = &camera position, which the
// caller uses; every register is kept for it).
static __declspec(naked) void FrameThunk()
{
    __asm {
        pushad
        pushfd
        call Materials_Frame
        popfd
        popad
        jmp dword ptr [g_frameNext]
    }
}

// ------------------------------------------------------------------- install
void Materials_Install()
{
    if (g_installed) return;
    g_installed = true;
    if (!g_hooks) {
        Log("[Materials] Hooks = 0: renderer left alone");
        return;
    }
    DWORD next = CallTarget(kSiteFrame);
    if (next != kFrameStock && !InThisModule(next)) {
        Log("disabled: 0x%08X calls 0x%08lX (another mod?)", kSiteFrame, next);
        return;
    }
    g_cvarOk = Sig(kCVarLookup, kCVarLookupSig, sizeof(kCVarLookupSig), "CVar lookup");
    g_outdoorOk = Sig(kGetActiveGuid, kGetActiveGuidSig, sizeof(kGetActiveGuidSig), "active player guid") &&
                  Sig(kObjectPtr, kObjectPtrSig, sizeof(kObjectPtrSig), "ObjectPtr") &&
                  Sig(kUnitOutdoors, kUnitOutdoorsSig, sizeof(kUnitOutdoorsSig), "unit outdoors");
    g_lightOk = Sig(kLightDirReadAt, kLightDirReadSig, sizeof(kLightDirReadSig), "shadow direction read");
    g_frameNext = next;
    if (!WriteCall(kSiteFrame, (void*)&FrameThunk)) {
        Log("disabled: could not patch 0x%08X", kSiteFrame);
        return;
    }
    Log("installed (graphics %s, surface detail %d): bumps %.2f, shine %.2f, fade %.0f..%.0f yd; before 0x%08lX",
        g_active ? "on" : "off", g_on, g_bumps, g_shine, g_fadeStart, g_fadeEnd, next);
}
