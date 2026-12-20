// framecheck.inl - catches the frame the screen goes dark, part of
// lighting.cpp's translation unit (it uses that file's device hooks, the real
// Get/Set pointers under them, the shadow hold flags and Log).
//
// WHY
//   With Centurion graphics on, the owner sees the whole screen, interface
//   included, go nearly black now and then, at some camera angles (12-20).
//   The interface is drawn after every one of our passes, so a dark interface
//   means the game drew somewhere other than the screen: a pass leaving a
//   render target, depth buffer, viewport or render state behind, or the
//   shadow scene's hold on the game's state never released. It is sporadic,
//   so the client has to catch it by itself.
//
// HOW
//   1. Every pass calls FrameCheck_Enter / FrameCheck_Leave around itself (the
//      hooks in lighting, the shadow scene, water, atmosphere, weather, sky,
//      materials, postfx). Leave compares the device's target, depth,
//      viewport, scissor, shaders, declaration and the render states the UI
//      depends on with what Enter saw, and logs what a pass left changed.
//      Both also log the shadow hold (g_ownOn) still on.
//   2. At Present, every kFcEvery frames, the back buffer is shrunk to
//      128 x 64 and a shader that keeps only pixels darker than [FrameCheck]
//      DarkLevel is drawn over it inside an occlusion query. The count comes
//      back frames later without a stall. When most of the screen turns dark
//      ([FrameCheck] DarkShare) the frame's record is logged: the passes that
//      ran, what they left changed, the shadow hold, and whether the frame
//      being shown is the back buffer the game should be drawing into.
//      Logged again when it lights up, with how long it lasted.
//   [FrameCheck] Enabled = 0 turns all of it off.

#include "framecheck_shaders.h"

static const char* const kFcNames[kFcCount] = { "lighting", "shadow scene", "water", "atmosphere", "weather",
                                                "sky", "materials", "postfx" };
static const D3DRENDERSTATETYPE kFcRS[] = {
    D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ZFUNC, D3DRS_ALPHATESTENABLE, D3DRS_ALPHAREF, D3DRS_ALPHAFUNC,
    D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_BLENDOP, D3DRS_SEPARATEALPHABLENDENABLE,
    D3DRS_COLORWRITEENABLE, D3DRS_CULLMODE, D3DRS_FILLMODE, D3DRS_STENCILENABLE, D3DRS_SCISSORTESTENABLE,
    D3DRS_CLIPPLANEENABLE, D3DRS_SRGBWRITEENABLE, D3DRS_FOGENABLE, D3DRS_DEPTHBIAS, D3DRS_SLOPESCALEDEPTHBIAS };
static const char* const kFcRSNames[] = {
    "ZENABLE", "ZWRITEENABLE", "ZFUNC", "ALPHATESTENABLE", "ALPHAREF", "ALPHAFUNC", "ALPHABLENDENABLE", "SRCBLEND",
    "DESTBLEND", "BLENDOP", "SEPARATEALPHABLEND", "COLORWRITEENABLE", "CULLMODE", "FILLMODE", "STENCILENABLE",
    "SCISSORTESTENABLE", "CLIPPLANEENABLE", "SRGBWRITEENABLE", "FOGENABLE", "DEPTHBIAS", "SLOPESCALEDEPTHBIAS" };
enum { kFcRSCount = sizeof(kFcRS) / sizeof(kFcRS[0]) };

struct FcState {
    void* rt;
    void* ds;
    D3DVIEWPORT9 vp;
    RECT scissor;
    void* vs;
    void* ps;
    void* decl;
    DWORD rs[kFcRSCount];
};

// What one frame (Present to Present) went through.
struct FcFrame {
    DWORD frame;
    DWORD ran;          // bit per pass
    DWORD leaked;       // bit per pass that left something changed
    bool  hold;         // the shadow hold was on at a pass boundary or at Present
    bool  offScreen;    // presented while the game's target 0 was not the back buffer
    void* presentRT;
    void* backBuffer;
    char  first[160];   // the frame's first leak, as logged
};

static const int   kFcEvery   = 6;           // frames between dark checks (10 a second at 60 fps)
static const int   kFcQueries = 4;
static const UINT  kFcW = 128, kFcH = 64;
static const int   kFcRing    = 32;

static int   g_fcOn        = 1;
static float g_fcDarkLevel = 0.05f;          // ~13 of 255
static float g_fcDarkShare = 0.85f;
static int   g_fcMaxEvents = 60;

static FcState g_fcAt[kFcCount];
static bool    g_fcIn[kFcCount];
static bool    g_fcCmpTargets[kFcCount];
static FcFrame g_fcRec[kFcRing];
static DWORD   g_fcFrame = 0;
static int     g_fcLeakLogs[kFcCount];
static DWORD   g_fcLeakCount[kFcCount];
static int     g_fcHoldLogs = 0;
static int     g_fcOffLogs = 0;
static int     g_fcEvents = 0;
static bool    g_fcDark = false;
static DWORD   g_fcDarkSince = 0, g_fcDarkSinceMs = 0;
static bool    g_fcBroken = false;            // objects failed once: the dark check stays off
static bool    g_fcSaidRun = false;
static bool    g_fcLoaded = false;

static IDirect3DDevice9*       g_fcDev = NULL;
static IDirect3DTexture9*      g_fcSmallTex = NULL;
static IDirect3DSurface9*      g_fcSmallSurf = NULL;
static IDirect3DSurface9*      g_fcTarget = NULL;
static IDirect3DPixelShader9*  g_fcPs = NULL;
static IDirect3DStateBlock9*   g_fcState = NULL;
static IDirect3DQuery9*        g_fcQ[kFcQueries] = {};
static DWORD                   g_fcQFrame[kFcQueries] = {};
static bool                    g_fcQBusy[kFcQueries] = {};

// Appends to buf (size bytes, n used so far); returns the new length, never past the end.
static int FcCat(char* buf, int n, int size, const char* fmt, ...)
{
    if (n < 0 || n >= size - 1) return n;
    va_list ap;
    va_start(ap, fmt);
    int k = _vsnprintf_s(buf + n, size - n, _TRUNCATE, fmt, ap);
    va_end(ap);
    return k < 0 ? (int)strlen(buf) : n + k;
}

static void FrameCheck_LoadSettings()
{
    g_fcOn = GetPrivateProfileIntA("FrameCheck", "Enabled", 1, g_ini) != 0;
    char buf[32];
    GetPrivateProfileStringA("FrameCheck", "DarkLevel", "0.05", buf, sizeof(buf), g_ini);
    float v = (float)atof(buf);
    if (v > 0.0f && v < 0.5f) g_fcDarkLevel = v;
    GetPrivateProfileStringA("FrameCheck", "DarkShare", "0.85", buf, sizeof(buf), g_ini);
    v = (float)atof(buf);
    if (v >= 0.3f && v <= 1.0f) g_fcDarkShare = v;
}

static FcFrame& FcCur()
{
    FcFrame& f = g_fcRec[g_fcFrame % kFcRing];
    if (f.frame != g_fcFrame) {
        memset(&f, 0, sizeof(f));
        f.frame = g_fcFrame;
    }
    return f;
}

// The device as the game would read it, past our Get hooks (which hand the
// game its own surfaces while a shadow hold is on).
static void FcRead(IDirect3DDevice9* dev, FcState& s)
{
    memset(&s, 0, sizeof(s));
    IDirect3DSurface9* rt = NULL, *ds = NULL;
    HRESULT hr = g_realGetRT ? g_realGetRT(dev, 0, &rt) : dev->GetRenderTarget(0, &rt);
    if (SUCCEEDED(hr) && rt) { s.rt = rt; rt->Release(); }
    hr = g_realGetDS ? g_realGetDS(dev, &ds) : dev->GetDepthStencilSurface(&ds);
    if (SUCCEEDED(hr) && ds) { s.ds = ds; ds->Release(); }
    dev->GetViewport(&s.vp);
    dev->GetScissorRect(&s.scissor);
    IDirect3DVertexShader9* vs = NULL;
    if (SUCCEEDED(dev->GetVertexShader(&vs)) && vs) { s.vs = vs; vs->Release(); }
    IDirect3DPixelShader9* ps = NULL;
    if (SUCCEEDED(dev->GetPixelShader(&ps)) && ps) { s.ps = ps; ps->Release(); }
    IDirect3DVertexDeclaration9* decl = NULL;
    if (SUCCEEDED(dev->GetVertexDeclaration(&decl)) && decl) { s.decl = decl; decl->Release(); }
    for (int i = 0; i < kFcRSCount; ++i)
        dev->GetRenderState(kFcRS[i], &s.rs[i]);
}

static void FcHold(const char* where)
{
    FcCur().hold = true;
    if (g_fcHoldLogs < 20) {
        ++g_fcHoldLogs;
        Log("framecheck: frame %lu: the shadow hold is still on at %s (hold %d, lightspace %d): the game's target "
            "and states are being held", g_fcFrame, where, g_ownHold ? 1 : 0, g_lightSpace);
    }
}

void FrameCheck_Enter(IDirect3DDevice9* dev, int pass, bool targets)
{
    if (!g_fcOn || !dev || pass < 0 || pass >= kFcCount) return;
    __try {
        FcCur().ran |= 1u << pass;
        if (g_ownOn && pass != kFcScene) FcHold(kFcNames[pass]);
        FcRead(dev, g_fcAt[pass]);
        g_fcCmpTargets[pass] = targets;
        g_fcIn[pass] = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_fcOn = 0;
        Log("framecheck: fault 0x%08lX reading the device: off for this session", GetExceptionCode());
    }
}

void FrameCheck_Leave(IDirect3DDevice9* dev, int pass)
{
    if (!g_fcOn || !dev || pass < 0 || pass >= kFcCount || !g_fcIn[pass]) return;
    g_fcIn[pass] = false;
    __try {
        if (g_ownOn) {
            char where[48] = "";
            FcCat(where, 0, sizeof(where), "the end of the %s pass", kFcNames[pass]);
            FcHold(where);
        }
        FcState now;
        FcRead(dev, now);
        const FcState& was = g_fcAt[pass];
        char msg[512] = "";
        int n = 0;
#define FC_ADD(...) (n = FcCat(msg, n, (int)sizeof(msg), __VA_ARGS__))
        if (g_fcCmpTargets[pass]) {
            if (now.rt != was.rt) FC_ADD(" target %p->%p", was.rt, now.rt);
            if (now.ds != was.ds) FC_ADD(" depth %p->%p", was.ds, now.ds);
            if (now.vp.X != was.vp.X || now.vp.Y != was.vp.Y || now.vp.Width != was.vp.Width ||
                now.vp.Height != was.vp.Height)
                FC_ADD(" viewport %lu,%lu %lux%lu->%lu,%lu %lux%lu", was.vp.X, was.vp.Y, was.vp.Width, was.vp.Height,
                       now.vp.X, now.vp.Y, now.vp.Width, now.vp.Height);
            if (pass != kFcScene && memcmp(&now.scissor, &was.scissor, sizeof(now.scissor)) != 0)
                FC_ADD(" scissor %ld,%ld,%ld,%ld->%ld,%ld,%ld,%ld", was.scissor.left, was.scissor.top,
                       was.scissor.right, was.scissor.bottom, now.scissor.left, now.scissor.top, now.scissor.right,
                       now.scissor.bottom);
        }
        // the game's shadow scene sets its own shaders and states for real (they
        // are the game's, its cache knows them): only colour writes count there
        bool scene = pass == kFcScene;
        if (!scene && now.vs != was.vs) FC_ADD(" vs %p->%p", was.vs, now.vs);
        if (!scene && now.ps != was.ps) FC_ADD(" ps %p->%p", was.ps, now.ps);
        if (!scene && now.decl != was.decl) FC_ADD(" decl %p->%p", was.decl, now.decl);
        for (int i = 0; i < kFcRSCount; ++i)
            if (now.rs[i] != was.rs[i] && (!scene || kFcRS[i] == D3DRS_COLORWRITEENABLE))
                FC_ADD(" %s %lu->%lu", kFcRSNames[i], was.rs[i], now.rs[i]);
#undef FC_ADD
        if (n == 0) return;
        FcFrame& f = FcCur();
        f.leaked |= 1u << pass;
        if (!f.first[0]) {
            FcCat(f.first, 0, sizeof(f.first), "%s:%s", kFcNames[pass], msg);
        }
        ++g_fcLeakCount[pass];
        if (g_fcLeakLogs[pass] < 12) {
            ++g_fcLeakLogs[pass];
            Log("framecheck: frame %lu: the %s pass left the device changed:%s%s", g_fcFrame, kFcNames[pass], msg,
                g_fcLeakLogs[pass] == 12 ? " (last line for this pass; counted from here)" : "");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_fcOn = 0;
        Log("framecheck: fault 0x%08lX comparing the device: off for this session", GetExceptionCode());
    }
}

static void FrameCheck_Release()
{
    RELEASE(g_fcSmallSurf);
    RELEASE(g_fcSmallTex);
    RELEASE(g_fcTarget);
    RELEASE(g_fcState);
    for (int i = 0; i < kFcQueries; ++i) { RELEASE(g_fcQ[i]); g_fcQBusy[i] = false; }
    g_fcDark = false;
}

static bool FcEnsure(IDirect3DDevice9* dev)
{
    if (g_fcBroken) return false;
    if (dev != g_fcDev) {
        // another device: the old one's objects went with it
        g_fcSmallSurf = NULL; g_fcSmallTex = NULL; g_fcTarget = NULL; g_fcState = NULL; g_fcPs = NULL;
        memset(g_fcQ, 0, sizeof(g_fcQ));
        memset(g_fcQBusy, 0, sizeof(g_fcQBusy));
        g_fcDev = dev;
    }
    if (g_fcSmallTex && g_fcTarget && g_fcPs && g_fcState && g_fcQ[0]) return true;
    bool ok = true;
    if (!g_fcPs) ok = SUCCEEDED(dev->CreatePixelShader((const DWORD*)kFrameCheckDarkPS, &g_fcPs));
    if (ok && !g_fcSmallTex)
        ok = SUCCEEDED(dev->CreateTexture(kFcW, kFcH, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT,
                                          &g_fcSmallTex, NULL)) &&
             SUCCEEDED(g_fcSmallTex->GetSurfaceLevel(0, &g_fcSmallSurf));
    if (ok && !g_fcTarget)
        ok = SUCCEEDED(dev->CreateRenderTarget(kFcW, kFcH, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE,
                                               &g_fcTarget, NULL));
    if (ok && !g_fcState) ok = SUCCEEDED(dev->CreateStateBlock(D3DSBT_ALL, &g_fcState));
    for (int i = 0; ok && i < kFcQueries; ++i)
        if (!g_fcQ[i]) ok = SUCCEEDED(dev->CreateQuery(D3DQUERYTYPE_OCCLUSION, &g_fcQ[i]));
    if (!ok) {
        g_fcBroken = true;
        FrameCheck_Release();
        RELEASE(g_fcPs);
        Log("framecheck: could not create its objects (occlusion queries?): the dark-screen check is off");
    }
    return ok;
}

static void FcLogFrame(const char* what, const FcFrame& f)
{
    char ran[160] = "", leaked[160] = "";
    int a = 0, b = 0;
    for (int p = 0; p < kFcCount; ++p) {
        if (f.ran & (1u << p)) a = FcCat(ran, a, sizeof(ran), "%s%s", a ? ", " : "", kFcNames[p]);
        if (f.leaked & (1u << p)) b = FcCat(leaked, b, sizeof(leaked), "%s%s", b ? ", " : "", kFcNames[p]);
    }
    Log("framecheck:   %s frame %lu: passes [%s], left changes [%s]%s%s, shadow hold %s, shown %s (target %p, back "
        "buffer %p)", what, f.frame, ran, leaked, f.first[0] ? ": " : "", f.first, f.hold ? "ON" : "off",
        f.offScreen ? "NOT the back buffer" : "the back buffer", f.presentRT, f.backBuffer);
}

static void FcResult(DWORD frame, DWORD dark)
{
    float share = (float)dark / (float)(kFcW * kFcH);
    if (!g_fcDark && share >= g_fcDarkShare) {
        g_fcDark = true;
        g_fcDarkSince = frame;
        g_fcDarkSinceMs = GetTickCount();
        if (g_fcEvents < g_fcMaxEvents) {
            ++g_fcEvents;
            DWORD amb = 0, dir = 0;
            __try { amb = kAmbientColor; dir = kDirectColor; } __except (EXCEPTION_EXECUTE_HANDLER) {}
            Log("framecheck: frame %lu: the screen went DARK (%.0f%% of it under %.0f/255); %s, sun shadows %d "
                "(map %d), render scale %s; shadow pass lately darkened %.1f%% of pixels (contact %.1f%%, dark AO "
                "%.1f%%); light colours ambient %06lX direct %06lX", frame, share * 100.0f, g_fcDarkLevel * 255.0f,
                g_active ? "Centurion graphics on" : "Centurion graphics off", g_optSun ? 1 : 0, SM_ON ? 1 : 0,
                RenderScale_Active() ? "on" : "off", g_cqLast[2] * 100, g_cqLast[0] * 100, g_cqLast[1] * 100,
                amb & 0xFFFFFF, dir & 0xFFFFFF);
            for (DWORD k = frame > 2 ? frame - 2 : 0; k <= frame; ++k) {
                const FcFrame& f = g_fcRec[k % kFcRing];
                if (f.frame == k) FcLogFrame(k == frame ? "this" : "before:", f);
            }
        }
    } else if (g_fcDark && share < g_fcDarkShare - 0.25f) {
        g_fcDark = false;
        if (g_fcEvents <= g_fcMaxEvents)
            Log("framecheck: frame %lu: the screen is lit again (%.0f%% dark) after %lu frames (%.1f s)", frame,
                share * 100.0f, frame - g_fcDarkSince, (GetTickCount() - g_fcDarkSinceMs) / 1000.0f);
    }
}

// Called by PresentHook before the real Present.
static void FrameCheck_Present(IDirect3DDevice9* dev)
{
    if (!g_fcLoaded) { g_fcLoaded = true; FrameCheck_LoadSettings(); }
    if (!g_fcOn || !dev) return;
    __try {
        FcFrame& f = FcCur();
        if (g_ownOn) {
            // nothing of ours draws across a Present: give the game its target and states back now
            FcHold("Present (released here)");
            OwnEnd();
        }
        IDirect3DSurface9* bb = NULL, *rt = NULL;
        if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb) bb->Release();
        HRESULT hr = g_realGetRT ? g_realGetRT(dev, 0, &rt) : dev->GetRenderTarget(0, &rt);
        if (SUCCEEDED(hr) && rt) rt->Release();
        f.presentRT = rt;
        f.backBuffer = bb;
        f.offScreen = rt && bb && rt != bb;
        if (f.offScreen && g_fcOffLogs < 20) {
            ++g_fcOffLogs;
            Log("framecheck: frame %lu: Present while the device's target 0 is %p, not the back buffer %p", g_fcFrame,
                rt, bb);
        }

        // results that are in (never waits)
        for (int i = 0; i < kFcQueries; ++i) {
            if (!g_fcQBusy[i] || !g_fcQ[i]) continue;
            DWORD count = 0;
            HRESULT q = g_fcQ[i]->GetData(&count, sizeof(count), 0);
            if (q == S_OK) { g_fcQBusy[i] = false; FcResult(g_fcQFrame[i], count); }
            else if (q != S_FALSE) g_fcQBusy[i] = false;
        }

        if (bb && (g_fcFrame % kFcEvery) == 0 && dev->TestCooperativeLevel() == D3D_OK && FcEnsure(dev)) {
            int slot = -1;
            for (int i = 0; i < kFcQueries && slot < 0; ++i)
                if (!g_fcQBusy[i]) slot = i;
            if (slot >= 0 && SUCCEEDED(dev->StretchRect(bb, NULL, g_fcSmallSurf, NULL, D3DTEXF_LINEAR))) {
                // (the depth buffer stays bound: it is at least this big, and z is off)
                IDirect3DSurface9* keepRT = NULL;
                if (g_realGetRT) g_realGetRT(dev, 0, &keepRT); else dev->GetRenderTarget(0, &keepRT);
                g_fcState->Capture();
                bool was = g_inPass;
                g_inPass = true;
                dev->SetRenderTarget(0, g_fcTarget);
                D3DVIEWPORT9 vp = { 0, 0, kFcW, kFcH, 0.0f, 1.0f };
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
                dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
                dev->SetVertexShader(NULL);
                dev->SetPixelShader(g_fcPs);
                dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
                float thr[4] = { g_fcDarkLevel, 0, 0, 0 };
                dev->SetPixelShaderConstantF(0, thr, 1);
                dev->SetTexture(0, g_fcSmallTex);
                dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
                dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
                dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
                dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
                dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
                dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
                // pixel centres sit on integer positions: the quad moves half a pixel up-left
                const float quad[4][6] = {
                    { -0.5f,             -0.5f,             0, 1, 0, 0 },
                    { kFcW - 0.5f,       -0.5f,             0, 1, 1, 0 },
                    { -0.5f,             kFcH - 0.5f,       0, 1, 0, 1 },
                    { kFcW - 0.5f,       kFcH - 0.5f,       0, 1, 1, 1 },
                };
                g_fcQ[slot]->Issue(D3DISSUE_BEGIN);
                dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(quad[0]));
                g_fcQ[slot]->Issue(D3DISSUE_END);
                g_fcQBusy[slot] = true;
                g_fcQFrame[slot] = g_fcFrame;
                dev->SetTexture(0, NULL);
                if (keepRT) dev->SetRenderTarget(0, keepRT);
                g_fcState->Apply();            // after the target: a target change resets the viewport
                RELEASE(keepRT);
                // the shaders again through the device hooks, so their trackers match the device
                IDirect3DVertexShader9* vs = NULL;
                if (SUCCEEDED(dev->GetVertexShader(&vs))) { dev->SetVertexShader(vs); if (vs) vs->Release(); }
                IDirect3DPixelShader9* ps = NULL;
                if (SUCCEEDED(dev->GetPixelShader(&ps))) { dev->SetPixelShader(ps); if (ps) ps->Release(); }
                g_inPass = was;
                if (!g_fcSaidRun) {
                    g_fcSaidRun = true;
                    Log("framecheck: watching for a dark screen (every %d frames: share of pixels under %.0f/255 >= "
                        "%.0f%%) and for passes that leave the device changed", kFcEvery, g_fcDarkLevel * 255.0f,
                        g_fcDarkShare * 100.0f);
                }
            }
        }
        if (g_fcFrame % 36000 == 0 && g_fcFrame) {
            char buf[256] = "";
            int n = 0;
            for (int p = 0; p < kFcCount; ++p)
                if (g_fcLeakCount[p])
                    n = FcCat(buf, n, sizeof(buf), "%s%s %lu", n ? ", " : "", kFcNames[p], g_fcLeakCount[p]);
            if (n) { Log("framecheck: frame %lu: passes that left changes so far: %s", g_fcFrame, buf); }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_fcOn = 0;
        Log("framecheck: fault 0x%08lX at Present: off for this session", GetExceptionCode());
    }
    ++g_fcFrame;
}
