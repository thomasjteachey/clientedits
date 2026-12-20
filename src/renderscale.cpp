// renderscale.cpp - render scale: the 3.3.5a world drawn into smaller colour and
// depth targets of our own, then brought up to the back buffer (FSR 1.0 in
// postfx.cpp) before the UI. [PostFX] RenderScale, the Centurion Graphics
// page's slider (centurionRenderScale); 100 = off and stock.
//
// HOW
//   No pass is resized. The targets are swapped at the device, and everything
//   above (the client's world, lighting, water, atmosphere, the outline mask,
//   the post pass) sees one smaller frame:
//     - at world start: render target 0 and the depth buffer are set to ours;
//     - while redirected, SetRenderTarget(back buffer) and
//       SetDepthStencilSurface(the client's depth) give ours, StretchRect from
//       or to the back buffer (the client's screen effects) uses ours with the
//       rectangle scaled, and the client's viewport and scissor rectangles
//       (window pixels) are scaled;
//     - at the world's end (postfx.cpp, 0x4F9281) the real targets are put back.
//   Our passes size themselves from the targets they find bound, so they need
//   no scaling: only the client's viewport is scaled (at its one call site),
//   never theirs.
//
// The device hooks sit UNDER lighting.cpp's (it calls RenderScale_HookDevice
// first), so its trackers see the client's own surfaces.
//
// WOW.EXE 3.3.5a 12340 ADDRESSES (read statically 2026-12-20)
//   0x004F8F42  `call 0x8C1770` in the world orchestrator 0x4F8EA0: the screen
//               effects' per-frame setup, before the orchestrator's clear and
//               first draw. Re-pointed to StartThunk: the original, then the
//               redirect.
//   0x004FB03D  `call 0x4F8EA0` (thiscall, no stack arguments). Re-pointed to
//               WorldThunk: the original, then end a redirect the world left
//               open (it can leave before 0x4F9281 when no world is loaded).
//   0x006A9B1D  `mov eax,[ecx+0xBC]; call eax` = IDirect3DDevice9::SetViewport
//               in the client's viewport apply (dev and rect already pushed).
//               Re-pointed to RenderScale_ClientViewport.
//   gx + 0xF6C  non-zero: the client applies its viewport again before the next
//               draw or clear (gx = [0xC5DF88]).
//   gx + 0x3B3C / +0x3B40  the client's cached back buffer and depth surfaces
//               (queried at device setup, never while redirected), which it
//               passes to SetRenderTarget / SetDepthStencilSurface / StretchRect.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "renderscale.h"

// ------------------------------------------------------------------ client ABI
static const DWORD kSiteStart        = 0x004F8F42;
static const DWORD kEffectsBegin     = 0x008C1770;
static const BYTE  kEffectsBeginSig[] = { 0x55, 0x8B, 0xEC, 0xA1, 0x74, 0x57, 0xD4, 0x00 };
static const DWORD kSiteWorld        = 0x004FB03D;
static const DWORD kOrchestrator     = 0x004F8EA0;
static const BYTE  kOrchestratorSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x34, 0xD9, 0xEE };
static const DWORD kSiteViewport     = 0x006A9B1D;
static const BYTE  kViewportSig[]    = { 0x8B, 0x81, 0xBC, 0x00, 0x00, 0x00, 0xFF, 0xD0 };
static const DWORD kGxDevicePtr      = 0x00C5DF88;
static const DWORD kGx_D3DDevice     = 0x397C;
static const DWORD kGx_ViewportDirty = 0xF6C;

static const D3DFORMAT kIntz = (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z');

enum { kVtReset = 16, kVtStretchRect = 34, kVtSetRenderTarget = 37, kVtSetDepthStencil = 39, kVtSetScissor = 75 };

typedef HRESULT (__stdcall* Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
typedef HRESULT (__stdcall* Stretch_t)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*, IDirect3DSurface9*,
                                       const RECT*, D3DTEXTUREFILTERTYPE);
typedef HRESULT (__stdcall* SetRT_t)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
typedef HRESULT (__stdcall* SetDS_t)(IDirect3DDevice9*, IDirect3DSurface9*);
typedef HRESULT (__stdcall* SetScissor_t)(IDirect3DDevice9*, const RECT*);

// ------------------------------------------------------------------ state
static char  g_dir[MAX_PATH];
static bool  g_installed = false;
static bool  g_patched   = false;
static bool  g_failed    = false;
static bool  g_saidRun   = false;
static bool  g_saidSkip  = false;
static float g_scale     = 1.0f;

static void**       g_vt = NULL;               // the hooked device vtable
static Reset_t      g_realReset = NULL;
static Stretch_t    g_realStretch = NULL;
static SetRT_t      g_realSetRT = NULL;
static SetDS_t      g_realSetDS = NULL;
static SetScissor_t g_realSetScissor = NULL;

static IDirect3DDevice9*   g_dev = NULL;       // the targets' device
static IDirect3DTexture9*  g_tex = NULL;       // the scaled colour
static IDirect3DSurface9*  g_surf = NULL;
static IDirect3DTexture9*  g_depthTex = NULL;  // the scaled depth (INTZ, when the client's is)
static IDirect3DSurface9*  g_depthSurf = NULL;
static UINT      g_w = 0, g_h = 0;             // scaled size
static UINT      g_fullW = 0, g_fullH = 0;     // back buffer size
static D3DFORMAT g_fmt = D3DFMT_UNKNOWN, g_depthFmt = D3DFMT_UNKNOWN;

static bool               g_active = false;
static IDirect3DSurface9* g_bb = NULL;         // held while active
static IDirect3DSurface9* g_clientDepth = NULL;// held while active
static IDirect3DSurface9* g_lastClientDepth = NULL;   // the pointer only, for ClientDepth

static DWORD g_effectsBeginFn = 0x008C1770;
static DWORD g_orchestratorFn = 0x004F8EA0;

// ------------------------------------------------------------------ helpers
static void Log(const char* fmt, ...)
{
    char path[MAX_PATH];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "%sAnimSpeedFix.log", g_dir);
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf_s(msg, sizeof(msg) - 2, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strlen(msg);
    char line[640];
    int len = _snprintf_s(line, sizeof(line), _TRUNCATE, "[renderscale pid%lu] %s\r\n", GetCurrentProcessId(), msg);
    if (len < 0) return;
    HANDLE h = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w;
    WriteFile(h, line, (DWORD)len, &w, NULL);
    CloseHandle(h);
}

#define RELEASE(p) do { if (p) { (p)->Release(); (p) = NULL; } } while (0)

static void ReleaseTargets()
{
    RELEASE(g_surf);
    RELEASE(g_tex);
    RELEASE(g_depthSurf);
    RELEASE(g_depthTex);
    g_w = g_h = 0;
    g_fmt = g_depthFmt = D3DFMT_UNKNOWN;
}

// The client reapplies its viewport (through ClientViewport) before drawing.
static void ViewportDirty()
{
    if (!g_patched) return;                // no client (the offline test)
    BYTE* gx = *(BYTE**)kGxDevicePtr;
    if (gx) *(DWORD*)(gx + kGx_ViewportDirty) = 1;
}

static void ScaleRect(LONG& left, LONG& top, LONG& right, LONG& bottom)
{
    float sx = (float)g_w / g_fullW, sy = (float)g_h / g_fullH;
    left   = (LONG)(left * sx + 0.5f);
    top    = (LONG)(top * sy + 0.5f);
    right  = (LONG)(right * sx + 0.5f);
    bottom = (LONG)(bottom * sy + 0.5f);
}

static bool SceneBound(IDirect3DDevice9* dev)
{
    IDirect3DSurface9* rt = NULL;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return false;
    bool scene = rt == g_surf;
    rt->Release();
    return scene;
}

// ------------------------------------------------------------- device hooks
static HRESULT __stdcall ResetHook(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
{
    if (dev == g_dev) {
        RenderScale_End(false);
        ReleaseTargets();
        g_lastClientDepth = NULL;
    }
    return g_realReset(dev, pp);
}

static HRESULT __stdcall StretchHook(IDirect3DDevice9* dev, IDirect3DSurface9* src, const RECT* srcRect,
                                     IDirect3DSurface9* dst, const RECT* dstRect, D3DTEXTUREFILTERTYPE filter)
{
    RECT s, d;
    if (g_active && dev == g_dev && (src == g_bb || dst == g_bb)) {
        if (src == g_bb) {
            src = g_surf;
            if (srcRect) { s = *srcRect; ScaleRect(s.left, s.top, s.right, s.bottom); srcRect = &s; }
        }
        if (dst == g_bb) {
            dst = g_surf;
            if (dstRect) { d = *dstRect; ScaleRect(d.left, d.top, d.right, d.bottom); dstRect = &d; }
        }
        if (filter == D3DTEXF_NONE) filter = D3DTEXF_LINEAR;   // the sizes may differ now
    }
    return g_realStretch(dev, src, srcRect, dst, dstRect, filter);
}

static HRESULT __stdcall SetRTHook(IDirect3DDevice9* dev, DWORD index, IDirect3DSurface9* s)
{
    if (g_active && dev == g_dev && index == 0 && s == g_bb)
        s = g_surf;
    return g_realSetRT(dev, index, s);
}

static HRESULT __stdcall SetDSHook(IDirect3DDevice9* dev, IDirect3DSurface9* s)
{
    if (s && dev == g_dev) {
        bool scene = g_active && SceneBound(dev);
        if (scene && s == g_clientDepth)
            s = g_depthSurf;              // the client's depth goes with the client's back buffer
        else if (!scene && s == g_depthSurf && g_lastClientDepth)
            s = g_lastClientDepth;        // one saved while redirected and put back later
    }
    return g_realSetDS(dev, s);
}

static HRESULT __stdcall SetScissorHook(IDirect3DDevice9* dev, const RECT* r)
{
    RECT s;
    if (g_active && dev == g_dev && r && SceneBound(dev)) {
        s = *r;
        ScaleRect(s.left, s.top, s.right, s.bottom);
        r = &s;
    }
    return g_realSetScissor(dev, r);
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

bool RenderScale_HookDevice(IDirect3DDevice9* dev)
{
    void** vt = *(void***)dev;
    if (vt == g_vt) return true;           // the runtime's devices share one vtable
    bool ok = HookSlot(vt, kVtReset, (void*)&ResetHook, (void**)&g_realReset) &&
              HookSlot(vt, kVtStretchRect, (void*)&StretchHook, (void**)&g_realStretch) &&
              HookSlot(vt, kVtSetRenderTarget, (void*)&SetRTHook, (void**)&g_realSetRT) &&
              HookSlot(vt, kVtSetDepthStencil, (void*)&SetDSHook, (void**)&g_realSetDS) &&
              HookSlot(vt, kVtSetScissor, (void*)&SetScissorHook, (void**)&g_realSetScissor);
    if (ok) g_vt = vt;
    else Log("could not hook the device: render scale off");
    return ok;
}

// ------------------------------------------------------------- the redirect
static bool Skip(const char* why)
{
    if (!g_saidSkip) Log("not scaled: %s", why);
    g_saidSkip = true;
    return false;
}

static bool EnsureTargets(IDirect3DDevice9* dev, const D3DSURFACE_DESC& bb, D3DFORMAT depthFmt)
{
    UINT w = (UINT)(bb.Width * g_scale + 0.5f), h = (UINT)(bb.Height * g_scale + 0.5f);
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    if (g_surf && g_dev == dev && g_w == w && g_h == h && g_fmt == bb.Format && g_depthFmt == depthFmt)
        return true;
    ReleaseTargets();
    bool ok = SUCCEEDED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, bb.Format, D3DPOOL_DEFAULT, &g_tex,
                                           NULL)) &&
              SUCCEEDED(g_tex->GetSurfaceLevel(0, &g_surf));
    if (ok && depthFmt == kIntz)
        ok = SUCCEEDED(dev->CreateTexture(w, h, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &g_depthTex,
                                          NULL)) &&
             SUCCEEDED(g_depthTex->GetSurfaceLevel(0, &g_depthSurf));
    else if (ok)
        ok = SUCCEEDED(dev->CreateDepthStencilSurface(w, h, depthFmt, D3DMULTISAMPLE_NONE, 0, FALSE, &g_depthSurf,
                                                      NULL));
    if (!ok) {
        Log("creating the %ux%u targets failed: render scale off for this session", w, h);
        ReleaseTargets();
        g_failed = true;
        return false;
    }
    g_dev = dev;
    g_w = w; g_h = h; g_fmt = bb.Format; g_depthFmt = depthFmt;
    Log("targets: %ux%u of %ux%u (depth %s)", w, h, bb.Width, bb.Height, depthFmt == kIntz ? "INTZ" : "plain");
    return true;
}

bool RenderScale_Begin(IDirect3DDevice9* dev)
{
    if (g_active) return true;
    if (g_scale >= 0.999f) {
        if (g_surf) ReleaseTargets();      // give the memory back
        return false;
    }
    if (g_failed || !dev || dev->TestCooperativeLevel() != D3D_OK || !RenderScale_HookDevice(dev))
        return false;
    if (g_dev && g_dev != dev) {           // a new device: the old one's objects went with it
        g_tex = NULL; g_surf = NULL; g_depthTex = NULL; g_depthSurf = NULL;
        g_w = g_h = 0; g_dev = NULL; g_lastClientDepth = NULL;
    }

    IDirect3DSurface9* rt = NULL, *bb = NULL, *ds = NULL;
    D3DSURFACE_DESC bd = {}, dd = {};
    bool ok = SUCCEEDED(dev->GetRenderTarget(0, &rt)) && rt &&
              SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb &&
              SUCCEEDED(dev->GetDepthStencilSurface(&ds)) && ds &&
              SUCCEEDED(bb->GetDesc(&bd)) && SUCCEEDED(ds->GetDesc(&dd));
    if (!ok)
        ok = Skip("no back buffer or depth buffer bound");
    else if (rt != bb)
        ok = Skip("the world starts in a target other than the back buffer");
    else if (bd.MultiSampleType != D3DMULTISAMPLE_NONE)
        ok = Skip("multisampling is on");
    else
        ok = EnsureTargets(dev, bd, dd.Format);
    if (rt) rt->Release();
    if (!ok) {
        if (bb) bb->Release();
        if (ds) ds->Release();
        return false;
    }

    g_bb = bb;                             // references kept until End
    g_clientDepth = ds;
    g_lastClientDepth = ds;
    g_fullW = bd.Width;
    g_fullH = bd.Height;
    // the true calls, past the hooks above ours: their trackers keep the client's surfaces
    if (FAILED(g_realSetRT(dev, 0, g_surf)) || FAILED(g_realSetDS(dev, g_depthSurf))) {
        g_realSetRT(dev, 0, g_bb);
        g_realSetDS(dev, g_clientDepth);
        RELEASE(g_bb);
        RELEASE(g_clientDepth);
        Log("the scaled targets cannot be bound: render scale off for this session");
        g_failed = true;
        return false;
    }
    g_active = true;
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER |
                        (dd.Format == D3DFMT_D16 ? 0 : D3DCLEAR_STENCIL), 0, 1.0f, 0);
    ViewportDirty();
    if (!g_saidRun) {
        g_saidRun = true;
        Log("first world drawn at %ux%u", g_w, g_h);
    }
    return true;
}

bool RenderScale_Active() { return g_active; }

IDirect3DTexture9* RenderScale_Scene() { return g_tex; }

void RenderScale_End(bool blit)
{
    if (!g_active) return;
    g_active = false;
    g_realSetRT(g_dev, 0, g_bb);
    g_realSetDS(g_dev, g_clientDepth);
    if (blit)
        g_realStretch(g_dev, g_surf, NULL, g_bb, NULL, D3DTEXF_LINEAR);
    RELEASE(g_bb);
    RELEASE(g_clientDepth);
    ViewportDirty();
}

IDirect3DSurface9* RenderScale_ClientDepth(IDirect3DSurface9* s)
{
    return (s && s == g_depthSurf && g_lastClientDepth) ? g_lastClientDepth : s;
}

bool RenderScale_IsWorldTarget(IDirect3DDevice9* dev, IDirect3DSurface9* rt)
{
    if (g_active && rt == g_surf) return true;
    IDirect3DSurface9* bb = NULL;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb) return false;
    bool same = bb == rt;
    bb->Release();
    return same;
}

void RenderScale_SetScale(float scale)
{
    g_scale = !(scale > 0.0f) || scale > 1.0f ? 1.0f : scale < 0.5f ? 0.5f : scale;
}

// ------------------------------------------------------------- client hooks
HRESULT __stdcall RenderScale_ClientViewport(IDirect3DDevice9* dev, const D3DVIEWPORT9* vp)
{
    D3DVIEWPORT9 v;
    if (g_active && dev == g_dev && vp && SceneBound(dev)) {
        v = *vp;
        LONG l = (LONG)v.X, t = (LONG)v.Y, r = (LONG)(v.X + v.Width), b = (LONG)(v.Y + v.Height);
        ScaleRect(l, t, r, b);
        v.X = l; v.Y = t; v.Width = r - l; v.Height = b - t;
        vp = &v;
    }
    return dev->SetViewport(vp);
}

static void __cdecl WorldStart()
{
    __try {
        BYTE* gx = *(BYTE**)kGxDevicePtr;
        RenderScale_Begin(gx ? *(IDirect3DDevice9**)(gx + kGx_D3DDevice) : NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
        Log("fault at world start (0x%08lX): render scale off for this session", GetExceptionCode());
    }
}

static void __cdecl WorldLeftOpen()
{
    if (!g_active) return;
    __try {
        RenderScale_End(true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
        Log("fault closing the redirect (0x%08lX): render scale off for this session", GetExceptionCode());
    }
}

// Replaces `call 0x8C1770` at 0x4F8F42.
static __declspec(naked) void StartThunk()
{
    __asm {
        call dword ptr [g_effectsBeginFn]
        pushad
        pushfd
        call WorldStart
        popfd
        popad
        ret
    }
}

// Replaces `call 0x4F8EA0` at 0x4FB03D (ecx = this goes straight through).
static __declspec(naked) void WorldThunk()
{
    __asm {
        call dword ptr [g_orchestratorFn]
        pushad
        pushfd
        call WorldLeftOpen
        popfd
        popad
        ret
    }
}

static bool Readable(const void* p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return (SIZE_T)((const BYTE*)p - (const BYTE*)mbi.BaseAddress) + n <= mbi.RegionSize;
}

static bool Sig(DWORD at, const BYTE* sig, size_t n)
{
    return Readable((const void*)at, n) && memcmp((const void*)at, sig, n) == 0;
}

static bool CallTargets(DWORD site, DWORD expect)
{
    return Readable((void*)site, 5) && *(BYTE*)site == 0xE8 && site + 5 + *(LONG*)(site + 1) == expect;
}

// `call to` at site, padded with nops to len bytes.
static bool WriteCall(DWORD site, void* to, size_t len)
{
    DWORD old = 0;
    if (!VirtualProtect((void*)site, len, PAGE_EXECUTE_READWRITE, &old))
        return false;
    *(BYTE*)site = 0xE8;
    *(LONG*)(site + 1) = (LONG)((DWORD)to - (site + 5));
    memset((void*)(site + 5), 0x90, len - 5);
    VirtualProtect((void*)site, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, len);
    return true;
}

bool RenderScale_Install(const char* dir)
{
    if (g_installed) return g_patched;
    g_installed = true;
    strcpy_s(g_dir, sizeof(g_dir), dir ? dir : "");
    if (!Sig(kEffectsBegin, kEffectsBeginSig, sizeof(kEffectsBeginSig)) ||
        !Sig(kOrchestrator, kOrchestratorSig, sizeof(kOrchestratorSig)) ||
        !CallTargets(kSiteStart, kEffectsBegin) || !CallTargets(kSiteWorld, kOrchestrator) ||
        !Sig(kSiteViewport, kViewportSig, sizeof(kViewportSig))) {
        Log("disabled: the client's code is not the stock code (another mod patched it?)");
        return false;
    }
    // The start hook last: without it nothing is redirected, so a partial patch is harmless.
    g_patched = WriteCall(kSiteViewport, (void*)&RenderScale_ClientViewport, sizeof(kViewportSig)) &&
                WriteCall(kSiteWorld, (void*)&WorldThunk, 5) &&
                WriteCall(kSiteStart, (void*)&StartThunk, 5);
    Log(g_patched ? "installed at 0x%08X, 0x%08X and 0x%08X" : "disabled: could not patch 0x%08X, 0x%08X or 0x%08X",
        kSiteStart, kSiteWorld, kSiteViewport);
    return g_patched;
}
