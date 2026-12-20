// postfx.cpp - edge anti-aliasing and sharpening for the 3.3.5a world: the
// WoW Forever client's post-process anti-aliasing and "image-based sharpening"
// options, rebuilt as our own pass (postfx_shaders.hlsl). [PostFX].
//
// WHAT IT DOES
//   Once a frame, when the world is finished (after the client's full-screen
//   glow / death / nether effects) and before the UI is drawn: copy render
//   target 0 into a texture (StretchRect; a multisampled target resolves), then
//   one full-screen draw back over it that
//     - anti-aliases luma edges (find the edge, walk along it to the end of the
//       stair step, take that share of the colour across the edge);
//     - sharpens everything else with an unsharp mask clamped to the
//       neighbours' range, so it cannot overshoot into halos.
//   The UI is drawn afterwards, untouched: text and icons are never blurred.
//
// SWITCH
//   It follows the Video > Effects "Centurion graphics" box (the
//   centurionGraphics CVar that lighting.cpp registers), polled every 250 ms;
//   before that CVar exists, [Lighting] Enabled. Centurion graphics needs
//   Multisampling off, so this is the anti-aliasing that goes with it. Each half
//   can be switched off on its own: [PostFX] AntiAlias = 0 / Sharpen = 0
//   (re-read when the ini changes). On a multisampled back buffer the AA half
//   stays off (the hardware already did it); sharpening still runs.
//   [PostFX] Hooks = 0 leaves the call site alone.
//
// WOW.EXE 3.3.5a 12340 ADDRESSES (read statically 2026-12-19)
//   0x004F9281  `call 0x8C1010` at the end of the world orchestrator 0x4F8EA0
//               (after the viewport restore 0x681F60 at 0x4F9279; the next call,
//               0x747AE0, only clears a flag on a list). 0x8C1010 draws the
//               full-screen world effects ([0xD45774]+0x30 enabled, the effect
//               object [0xD45780] vtable +4 "active" / +8 "render") and puts the
//               viewport back to the whole target. Re-pointed to WorldEndHook:
//               the original, then our pass. The other caller of 0x8C1010
//               (0x4E621E) is left alone. Lumenveil (retired) patched this same
//               site; if anything else has, the call target check fails and the
//               pass stays off.
//   [0xC5DF88]+0x397C  the IDirect3DDevice9* (as lighting.cpp).
//   0x00767460  CVar lookup cdecl(name) -> CVar*, +0x28 the value string.
//
// D3D9 HOOKS
//   Reset (slot 16) is chained, not replaced: the slot's current entry
//   (lighting.cpp's ResetHook when that runs) is kept and called after our
//   pool-DEFAULT objects are released. Our pass's calls go through whatever
//   other hooks sit on the device (lighting.cpp's SetVertexShader / render
//   state / viewport / pixel-shader hooks see them, as they see the client's);
//   after the state block puts the device back, the vertex and pixel shaders
//   are set again through those hooks so their trackers match the device.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "postfx.h"
#include "postfx_shaders.h"

// ------------------------------------------------------------------ client ABI
static const DWORD kSiteWorldEnd     = 0x004F9281;
static const DWORD kWorldEffects     = 0x008C1010;
static const BYTE  kWorldEffectsSig[] = { 0x55, 0x8B, 0xEC, 0xA1, 0x74, 0x57, 0xD4, 0x00 };
static const DWORD kGxDevicePtr      = 0x00C5DF88;
static const DWORD kGx_D3DDevice     = 0x397C;
static const DWORD kCVarLookup       = 0x00767460;
static const BYTE  kCVarLookupSig[]  = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x85, 0xC0 };
static const int   kCVarValue        = 0x28;
static const char  kCVarName[]       = "centurionGraphics";
static const int   kVtReset          = 16;     // IDirect3DDevice9

typedef void*   (__cdecl*  CVarLookup_t)(const char* name);
typedef HRESULT (__stdcall* Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

// ------------------------------------------------------------------ settings
static int   g_hooks        = 1;
static int   g_enabled      = 0;       // [Lighting] Enabled until the CVar is there
static int   g_aa           = 1;
static int   g_sharpen      = 1;
static float g_sharpenAmount = 0.6f;   // unsharp gain (clamped, so no halos)
static float g_edgeMin      = 0.05f;   // luma contrast below which nothing is an edge
static float g_subpix       = 0.75f;   // share of the lone-pixel low-pass
static char  g_dir[MAX_PATH];
static char  g_ini[MAX_PATH];
static FILETIME g_iniTime;

// ------------------------------------------------------------------ state
static bool  g_installed = false;
static bool  g_failed    = false;      // a fault: off for the session
static bool  g_active    = false;
static bool  g_cvarOk    = false;
static DWORD g_nextPoll  = 0;
static DWORD g_nextIni   = 0;
static bool  g_saidPure  = false;
static bool  g_saidRun   = false;

static IDirect3DDevice9*            g_dev   = NULL;
static IDirect3DTexture9*           g_tex   = NULL;   // the frame copy
static IDirect3DSurface9*           g_surf  = NULL;
static UINT                         g_w = 0, g_h = 0;
static D3DFORMAT                    g_fmt   = D3DFMT_UNKNOWN;
static IDirect3DStateBlock9*        g_state = NULL;
static IDirect3DVertexDeclaration9* g_decl  = NULL;
static IDirect3DVertexShader9*      g_vs    = NULL;
static IDirect3DPixelShader9*       g_ps    = NULL;
static Reset_t                      g_realReset = NULL;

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
    int len = _snprintf_s(line, sizeof(line), _TRUNCATE, "[postfx pid%lu] %s\r\n", GetCurrentProcessId(), msg);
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

static float IniFloat(const char* key, float def, float lo, float hi)
{
    char buf[64];
    char defs[32];
    _snprintf_s(defs, sizeof(defs), _TRUNCATE, "%g", def);
    GetPrivateProfileStringA("PostFX", key, defs, buf, sizeof(buf), g_ini);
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
    g_aa            = GetPrivateProfileIntA("PostFX", "AntiAlias", 1, g_ini) != 0;
    g_sharpen       = GetPrivateProfileIntA("PostFX", "Sharpen", 1, g_ini) != 0;
    g_sharpenAmount = IniFloat("SharpenAmount", 0.6f, 0.0f, 2.0f);
    g_edgeMin       = IniFloat("EdgeThreshold", 0.05f, 0.01f, 0.5f);
    g_subpix        = IniFloat("SubPixel", 0.75f, 0.0f, 1.0f);
}

void PostFx_LoadSettings(const char* dir)
{
    strcpy_s(g_dir, sizeof(g_dir), dir ? dir : "");
    _snprintf_s(g_ini, sizeof(g_ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);
    g_hooks   = GetPrivateProfileIntA("PostFX", "Hooks", 1, g_ini);
    g_enabled = GetPrivateProfileIntA("Lighting", "Enabled", 0, g_ini);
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

// Pool-DEFAULT objects and the state block: gone before every Reset.
static void ReleaseFrameObjects()
{
    RELEASE(g_surf);
    RELEASE(g_tex);
    RELEASE(g_state);
    g_w = g_h = 0;
    g_fmt = D3DFMT_UNKNOWN;
}

static void ReleaseAll()
{
    ReleaseFrameObjects();
    RELEASE(g_decl);
    RELEASE(g_vs);
    RELEASE(g_ps);
}

static HRESULT __stdcall ResetHook(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
{
    if (dev == g_dev)
        ReleaseFrameObjects();
    return g_realReset(dev, pp);
}

// Chain onto Reset: whatever is in the slot now (lighting.cpp's hook, or the
// runtime's own) is called after our release.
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

static bool EnsureObjects(IDirect3DDevice9* dev, const D3DSURFACE_DESC& d)
{
    if (dev != g_dev) {
        // A new device: its predecessor's objects went with it.
        g_surf = NULL; g_tex = NULL; g_state = NULL; g_decl = NULL; g_vs = NULL; g_ps = NULL;
        g_w = g_h = 0;
        g_fmt = D3DFMT_UNKNOWN;
        D3DDEVICE_CREATION_PARAMETERS cp;
        if (SUCCEEDED(dev->GetCreationParameters(&cp)) && (cp.BehaviorFlags & D3DCREATE_PUREDEVICE)) {
            if (!g_saidPure)
                Log("the device is PUREDEVICE (no state reads): post-processing off. "
                    "[Lighting] Hooks = 1 creates it without that flag");
            g_saidPure = true;
            return false;
        }
        if (!HookReset(dev)) {
            Log("could not hook Reset: post-processing off");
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
            FAILED(dev->CreateVertexShader((const DWORD*)kPostFxVS, &g_vs)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kPostFxPS, &g_ps))) {
            Log("creating the shaders failed (needs shader model 3): post-processing off");
            ReleaseAll();
            g_failed = true;
            return false;
        }
    }
    D3DFORMAT fmt = (d.Format == D3DFMT_X8R8G8B8 || d.Format == D3DFMT_A8R8G8B8) ? d.Format : D3DFMT_A8R8G8B8;
    if (!g_tex || g_w != d.Width || g_h != d.Height || g_fmt != fmt) {
        RELEASE(g_surf);
        RELEASE(g_tex);
        if (FAILED(dev->CreateTexture(d.Width, d.Height, 1, D3DUSAGE_RENDERTARGET, fmt, D3DPOOL_DEFAULT,
                                      &g_tex, NULL)) ||
            FAILED(g_tex->GetSurfaceLevel(0, &g_surf))) {
            Log("creating the %ux%u frame copy failed: post-processing off", d.Width, d.Height);
            ReleaseAll();
            g_failed = true;
            return false;
        }
        g_w = d.Width; g_h = d.Height; g_fmt = fmt;
    }
    if (!g_state && FAILED(dev->CreateStateBlock(D3DSBT_ALL, &g_state))) {
        Log("CreateStateBlock failed: post-processing off");
        g_failed = true;
        return false;
    }
    return true;
}

// ------------------------------------------------------------------ the pass
// Returns false when it did not draw (off, unsupported, a failure).
static bool RunPass(IDirect3DDevice9* dev, bool aa, bool sharpen)
{
    IDirect3DSurface9* rt = NULL;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt)
        return false;
    D3DSURFACE_DESC d = {};
    rt->GetDesc(&d);
    if (d.MultiSampleType != D3DMULTISAMPLE_NONE)
        aa = false;                    // the hardware anti-aliased it already
    if ((!aa && !sharpen) || d.Width < 8 || d.Height < 8 || !EnsureObjects(dev, d) ||
        FAILED(dev->StretchRect(rt, NULL, g_surf, NULL, D3DTEXF_NONE))) {
        rt->Release();
        return false;
    }
    rt->Release();

    g_state->Capture();
    D3DVIEWPORT9 vp = { 0, 0, d.Width, d.Height, 0.0f, 1.0f };
    dev->SetViewport(&vp);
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
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                D3DCOLORWRITEENABLE_BLUE);
    dev->SetTexture(0, g_tex);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->SetVertexDeclaration(g_decl);
    dev->SetVertexShader(g_vs);
    dev->SetPixelShader(g_ps);
    float c[8] = {
        1.0f / d.Width, 1.0f / d.Height, (float)d.Width, (float)d.Height,
        aa ? 1.0f : 0.0f, sharpen ? g_sharpenAmount : 0.0f, g_edgeMin, g_subpix,
    };
    dev->SetPixelShaderConstantF(0, c, 2);

    // One triangle over the screen; D3D9 maps pixel centres to integer
    // positions, so the positions move half a pixel up-left (xy = clip, zw = uv).
    float ox = -1.0f / d.Width, oy = 1.0f / d.Height;
    const float tri[3][4] = {
        { -1 + ox,  1 + oy, 0, 0 },
        {  3 + ox,  1 + oy, 2, 0 },
        { -1 + ox, -3 + oy, 0, 2 },
    };
    HRESULT hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(tri[0]));

    dev->SetTexture(0, NULL);
    g_state->Apply();
    // The state block put the device back without the device hooks seeing it:
    // set the shaders again through them so their trackers match the device.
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
    return SUCCEEDED(hr);
}

// ------------------------------------------------------------------ the switch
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
                    Log("%s = %s: anti-aliasing %s, sharpening %s", kCVarName, v,
                        on && g_aa ? "on" : "off", on && g_sharpen ? "on" : "off");
                    if (!on)
                        ReleaseFrameObjects();     // give the frame copy's memory back
                }
            }
        }
    }
    if ((int)(now - g_nextIni) >= 0) {
        g_nextIni = now + 1000;
        FILETIME t;
        if (IniTime(t) && CompareFileTime(&t, &g_iniTime) != 0) {
            g_iniTime = t;
            ReadSettings();
            Log("ini changed: AntiAlias %d, Sharpen %d (%.2f), EdgeThreshold %.3f, SubPixel %.2f",
                g_aa, g_sharpen, g_sharpenAmount, g_edgeMin, g_subpix);
        }
    }
}

static void __cdecl WorldEndHook()
{
    ((void(__cdecl*)())kWorldEffects)();
    if (g_failed)
        return;
    __try {
        Poll();
        if (!g_active || (!g_aa && !g_sharpen))
            return;
        BYTE* gx = *(BYTE**)kGxDevicePtr;
        IDirect3DDevice9* dev = gx ? *(IDirect3DDevice9**)(gx + kGx_D3DDevice) : NULL;
        if (!dev || dev->TestCooperativeLevel() != D3D_OK)
            return;
        bool drew = RunPass(dev, g_aa != 0, g_sharpen != 0);
        if (drew && !g_saidRun) {
            g_saidRun = true;
            Log("first frame drawn: %ux%u, anti-aliasing %d, sharpening %d (%.2f)", g_w, g_h, g_aa,
                g_sharpen, g_sharpenAmount);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
        Log("fault in the pass (0x%08lX): post-processing off for this session", GetExceptionCode());
    }
}

void PostFx_Install()
{
    if (g_installed)
        return;
    g_installed = true;
    if (!g_hooks) {
        Log("[PostFX] Hooks = 0: renderer left alone");
        return;
    }
    if (!Sig(kWorldEffects, kWorldEffectsSig, sizeof(kWorldEffectsSig), "world effects 0x8C1010"))
        return;
    if (!CallTargets(kSiteWorldEnd, kWorldEffects)) {
        Log("disabled: 0x%08X is not `call 0x%08X` (another mod patched it?)", kSiteWorldEnd, kWorldEffects);
        return;
    }
    g_cvarOk = Sig(kCVarLookup, kCVarLookupSig, sizeof(kCVarLookupSig), "CVar lookup");
    if (!WriteCall(kSiteWorldEnd, (void*)&WorldEndHook)) {
        Log("disabled: could not patch 0x%08X", kSiteWorldEnd);
        return;
    }
    Log("installed at 0x%08X (follows %s, now %s; AntiAlias %d, Sharpen %d)", kSiteWorldEnd, kCVarName,
        g_active ? "on" : "off", g_aa, g_sharpen);
}
