// lighting.cpp - screen-space ambient occlusion and sun contact shadows for the
// 3.3.5a world (phase 1 of the modern-lighting work). [Lighting], OFF by default.
//
// WHAT IT DOES
//   Once a frame, after the solid world is drawn and before water, particles and
//   the UI, two full-screen passes read the client's depth buffer:
//     1. at Resolution x size: ambient occlusion (a hemisphere of samples around
//        each pixel) and a sun contact shadow (a short march toward the sun
//        through the depth buffer), into a small A8R8G8B8 target;
//     2. at full size: a depth-aware 4x4 filter of that target, multiplied into
//        the frame by the blend state.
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

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lighting.h"
#include "lighting_shaders.h"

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
#define kSkyCenter     ((const float*)0x00D38B18)   // log only: the visible sun is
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
static int   g_indoorShadows = 0;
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
static Reset_t                 g_realReset = NULL;
static DWORD                   g_frameOrig = kFrameTarget;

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
    g_debug         = IniInt  ("Debug",           0,     0, 3);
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
    g_indoorShadows = IniInt  ("IndoorShadows",   0,     0, 1);
    if (g_aoFadeEnd <= g_aoFadeStart) g_aoFadeEnd = g_aoFadeStart + 1.0f;
    if (g_shFadeEnd <= g_shFadeStart) g_shFadeEnd = g_shFadeStart + 1.0f;
    g_logLeft = g_logFrames;
}

void Lighting_LoadSettings(const char* dir)
{
    strcpy_s(g_dir, sizeof(g_dir), dir ? dir : "");
    _snprintf_s(g_ini, sizeof(g_ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);
    g_enabled = GetPrivateProfileIntA("Lighting", "Enabled", 0, g_ini);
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
static void ReleaseFrameObjects()
{
    RELEASE(g_lowSurf);
    RELEASE(g_lowTex);
    RELEASE(g_state);
    g_lowW = g_lowH = 0;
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

static HRESULT __stdcall ResetHook(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
{
    ReleaseFrameObjects();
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
        HookReset(*out);
        g_dev = *out;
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
    float sunUp = sunElev * 5.0f;
    sunUp = sunUp < 0 ? 0 : sunUp > 1 ? 1 : sunUp;
    float ambL = Luminance(kAmbientColor), dirL = Luminance(kDirectColor);
    float shadowW = (sl > 1e-4f && dirL > 0.01f) ? g_shStrength * sunUp * g_outdoor : 0.0f;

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

    if (!EnsureObjects(dev, dd.Width, dd.Height)) {
        Log("could not create the pass objects; lighting off");
        g_failed = true;
        depthTex->Release();
        depth->Release();
        return;
    }

    IDirect3DSurface9* rt = NULL;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) {
        depthTex->Release();
        depth->Release();
        return;
    }

    g_state->Capture();

    const float c[10][4] = {
        { (float)dd.Width, (float)dd.Height, 1.0f / dd.Width, 1.0f / dd.Height },
        { (float)vp.X, (float)vp.Y, (float)vp.Width, (float)vp.Height },
        { proj[0], proj[5], proj[8], proj[9] },
        { depthA, depthB, farLimit, (float)g_lowW / dd.Width },
        { sunV[0], sunV[1], sunV[2], shadowW },
        { g_aoRadius, g_aoStrength, g_shLength, g_shThickness },
        { g_aoFadeStart, g_aoFadeEnd, g_shFadeStart, g_shFadeEnd },
        { ambL, dirL, (float)g_debug, 0.0f },
        { (float)g_lowW, (float)g_lowH, 1.0f / g_lowW, 1.0f / g_lowH },
        { (float)g_aoSamples, (float)g_shSteps, g_normalBias, 0.0f },
    };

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
    dev->SetPixelShader(g_psOcc);
    dev->SetPixelShaderConstantF(0, &c[0][0], 10);
    DrawFullScreen(dev);

    // pass 2: filter and multiply into the frame
    dev->SetRenderTarget(0, rt);
    D3DVIEWPORT9 worldVp = vp;
    worldVp.MinZ = 0.0f;
    worldVp.MaxZ = 1.0f;
    dev->SetViewport(&worldVp);
    dev->SetTexture(1, g_lowTex);
    dev->SetPixelShader(g_psCmp);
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
    DrawFullScreen(dev);

    // put everything back
    dev->SetTexture(0, NULL);
    dev->SetTexture(1, NULL);
    dev->SetDepthStencilSurface(depth);
    g_state->Apply();

    rt->Release();
    depthTex->Release();
    depth->Release();
}

static void __cdecl Lighting_Frame()
{
    if (g_failed)
        return;
    ++g_frameNo;
    __try {
        PollControls();
        if (!g_active)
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
            g_decl = NULL; g_vs = NULL; g_psOcc = NULL; g_psCmp = NULL;
            g_lowW = g_lowH = 0;
            g_dev = dev;
            HookReset(dev);
            if (g_failed)
                return;
        }
        if (dev->TestCooperativeLevel() != D3D_OK)
            return;
        RunPass(dev);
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
    Log("installed (graphics %s): resolution %.2f, AO %.2f x %.2f yd (%d samples), shadow %.2f x %.1f yd "
        "(%d steps, %.1f yd thick), debug %d; switch = %s",
        g_active ? "on" : "off", g_resolution, g_aoStrength, g_aoRadius, g_aoSamples, g_shStrength, g_shLength,
        g_shSteps, g_shThickness, g_debug, g_cvarOk ? kCVarName : "ini only");
}
