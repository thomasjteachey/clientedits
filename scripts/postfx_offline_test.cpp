// postfx_offline_test.cpp - runs postfx.cpp's real shaders and pass on a real
// Direct3D 9 device (hidden window), no game needed.
//
// Checks:
//   AA      a hard, shallow dark/light edge (stair steps 10 px long) gets
//           in-between shades along its steps, several distinct levels, and
//           the flat areas away from it do not change.
//   sharpen (AA off) a faint 1 px checker (texture detail) gains contrast, a
//           hard 0.2 -> 0.8 step gets no halo on either side, flat areas do
//           not change.
//   off     both halves off: no draw, image unchanged.
//   state   the device's render states, viewport, FVF and texture are back
//           to what they were before the pass.
//   tone    the filmic curve alone: grey 0.5 stays, 0.25 darkens, 0.75 brightens.
//   bloom   a white square on a dark ground lights the ground around it.
//   expo    the first frame is unchanged; a sudden dark frame comes out darker
//           still, then settles back to itself.
//   reset   Reset succeeds after a pass (our pool-DEFAULT copy is released by
//           the chained Reset hook) and the pass still works afterwards.
//   scale   renderscale.cpp: the targets are swapped and put back; the client's
//           calls (its cached back buffer and depth, its screen copy, viewport
//           and scissor) land in the scaled ones; a texture target keeps the
//           full depth; the outline mask follows. FSR: closer to a full-size
//           render than a bilinear stretch, no overshoot, flat stays flat, and
//           RCAS sharpens. Reset in the middle of a redirect succeeds.
//
// Build + run: scripts\postfx_offline_test.bat
#include "../src/postfx.cpp"
void FrameCheck_Enter(IDirect3DDevice9*, int, bool) {}       // framecheck.inl (in lighting.cpp)
void FrameCheck_Leave(IDirect3DDevice9*, int) {}
bool Lighting_InShadowScene() { return false; }   // lighting.cpp
void GfxOptions_Poll() {}          // gfxoptions.cpp: the page's CVars (no client here)
float Sky_NightDarkness() { return 0.0f; }  // sky.cpp: darker nights (no client here)
#include <math.h>
#pragma comment(lib, "d3d9.lib")
#pragma comment(lib, "user32.lib")

static const UINT W = 256, H = 160;
static int g_failures = 0;

static void Check(const char* what, bool ok, double v)
{
    printf("  [%s] %-62s v=%.3f\n", ok ? "PASS" : "FAIL", what, v);
    if (!ok) ++g_failures;
}

struct Vtx { float x, y, z, rhw; DWORD c; };

static DWORD Grey(float g)
{
    int v = (int)(g * 255.0f + 0.5f);
    return D3DCOLOR_XRGB(v, v, v);
}

static void Quad(IDirect3DDevice9* dev, float x0, float y0, float x1, float y1, float y1r, float y0r,
                 DWORD cl, DWORD cr)
{
    // x0..x1 wide; the left side spans y0..y1, the right side y0r..y1r
    Vtx v[4] = {
        { x0, y0, 0.5f, 1, cl }, { x1, y0r, 0.5f, 1, cr },
        { x0, y1, 0.5f, 1, cl }, { x1, y1r, 0.5f, 1, cr },
    };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(Vtx));
}

static void BeginScene(IDirect3DDevice9* dev, float bg)
{
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, Grey(bg), 1.0f, 0);
    dev->SetVertexShader(NULL);
    dev->SetPixelShader(NULL);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetTexture(0, NULL);
}

// Scene A: light background, dark region below a shallow edge (y 70 -> 95).
static void SceneEdge(IDirect3DDevice9* dev)
{
    BeginScene(dev, 0.8f);
    Quad(dev, 0, 70, (float)W, (float)H, (float)H, 95, Grey(0.1f), Grey(0.1f));
}

// Scene B: 0.2 background; x 0..120 flat 0.5 holding a faint 1 px checker
// (0.45 / 0.55) at x 40..100, y 40..120; x 180.. a hard step up to 0.8.
static void SceneDetail(IDirect3DDevice9* dev)
{
    BeginScene(dev, 0.2f);
    Quad(dev, 0, 0, 120, (float)H, (float)H, 0, Grey(0.5f), Grey(0.5f));
    Quad(dev, 180, 0, (float)W, (float)H, (float)H, 0, Grey(0.8f), Grey(0.8f));
    static Vtx pts[60 * 80];
    int n = 0;
    for (int y = 40; y < 120; ++y)
        for (int x = 40; x < 100; ++x, ++n) {
            Vtx v = { (float)x, (float)y, 0.5f, 1, Grey(((x + y) & 1) ? 0.55f : 0.45f) };
            pts[n] = v;
        }
    dev->DrawPrimitiveUP(D3DPT_POINTLIST, n, pts, sizeof(Vtx));
}

// The same faint checker with 3 px cells: a game texture magnified 3x on a
// big screen, where a 1-pixel mask finds nothing to sharpen.
static void SceneDetailWide(IDirect3DDevice9* dev)
{
    BeginScene(dev, 0.2f);
    Quad(dev, 0, 0, 120, (float)H, (float)H, 0, Grey(0.5f), Grey(0.5f));
    Quad(dev, 180, 0, (float)W, (float)H, (float)H, 0, Grey(0.8f), Grey(0.8f));
    static Vtx pts[60 * 80];
    int n = 0;
    for (int y = 40; y < 120; ++y)
        for (int x = 40; x < 100; ++x, ++n) {
            Vtx v = { (float)x, (float)y, 0.5f, 1, Grey(((x / 3 + y / 3) & 1) ? 0.55f : 0.45f) };
            pts[n] = v;
        }
    dev->DrawPrimitiveUP(D3DPT_POINTLIST, n, pts, sizeof(Vtx));
}

static bool Grab(IDirect3DDevice9* dev, float* out)
{
    IDirect3DSurface9* rt = NULL, *sys = NULL;
    if (FAILED(dev->GetRenderTarget(0, &rt))) return false;
    bool ok = SUCCEEDED(dev->CreateOffscreenPlainSurface(W, H, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL)) &&
              SUCCEEDED(dev->GetRenderTargetData(rt, sys));
    if (ok) {
        D3DLOCKED_RECT lr;
        ok = SUCCEEDED(sys->LockRect(&lr, NULL, D3DLOCK_READONLY));
        if (ok) {
            for (UINT y = 0; y < H; ++y) {
                const DWORD* row = (const DWORD*)((const BYTE*)lr.pBits + y * lr.Pitch);
                for (UINT x = 0; x < W; ++x) {
                    DWORD c = row[x];
                    out[y * W + x] = (0.299f * ((c >> 16) & 255) + 0.587f * ((c >> 8) & 255) +
                                      0.114f * (c & 255)) / 255.0f;
                }
            }
            sys->UnlockRect();
        }
    }
    if (sys) sys->Release();
    rt->Release();
    return ok;
}

static double MaxDiffRows(const float* a, const float* b, UINT y0, UINT y1, UINT x0 = 0, UINT x1 = W)
{
    double m = 0;
    for (UINT y = y0; y < y1; ++y)
        for (UINT x = x0; x < x1; ++x)
            m = fmax(m, fabs(a[y * W + x] - b[y * W + x]));
    return m;
}

static bool Pass(IDirect3DDevice9* dev, bool aa, bool sharpen)
{
    dev->BeginScene();
    bool drew = RunPass(dev, aa, sharpen);
    dev->EndScene();
    return drew;
}

// ------------------------------------------------------------- render scale
// Geometry in clip space (fixed function, identity transforms), so the viewport
// sizes it: a slanted dark region on a light ground, a thin diagonal bar, and a
// flat strip at the top.
struct ClipVtx { float x, y, z; DWORD c; };

static void ClipQuad(IDirect3DDevice9* dev, float x0, float y0, float x1, float y1, float x2, float y2,
                     float x3, float y3, float z, DWORD c)
{
    ClipVtx v[4] = { { x0, y0, z, c }, { x1, y1, z, c }, { x2, y2, z, c }, { x3, y3, z, c } };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, 2, v, sizeof(ClipVtx));
}

static void SceneShapes(IDirect3DDevice9* dev, bool depthTest)
{
    D3DMATRIX id = {};
    id._11 = id._22 = id._33 = id._44 = 1;
    dev->SetTransform(D3DTS_WORLD, &id);
    dev->SetTransform(D3DTS_VIEW, &id);
    dev->SetTransform(D3DTS_PROJECTION, &id);
    dev->SetVertexShader(NULL);
    dev->SetPixelShader(NULL);
    dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
    dev->SetTexture(0, NULL);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZENABLE, depthTest ? D3DZB_TRUE : D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    ClipQuad(dev, -1, 1, 1, 1, 1, -1, -1, -1, 0.9f, Grey(0.75f));
    ClipQuad(dev, -1, -0.1f, 1, -0.45f, 1, -1, -1, -1, 0.5f, Grey(0.2f));          // slanted region
    ClipQuad(dev, -0.8f, 0.0f, -0.74f, 0.0f, -0.14f, 0.7f, -0.2f, 0.7f, 0.5f, Grey(0.1f));   // thin bar
    ClipQuad(dev, 0.2f, 0.6f, 0.7f, 0.6f, 0.7f, 0.1f, 0.2f, 0.1f, 0.3f, Grey(0.4f));          // near square
    if (depthTest)          // farther, over the near square: must stay hidden there
        ClipQuad(dev, 0.3f, 0.5f, 0.6f, 0.5f, 0.6f, 0.2f, 0.3f, 0.2f, 0.6f, Grey(1.0f));
}

static double MeanError(const float* a, const float* b)
{
    double s = 0;
    for (UINT i = 0; i < W * H; ++i) s += fabs(a[i] - b[i]);
    return s / (W * H);
}

static void Range(const float* a, double& lo, double& hi)
{
    lo = 1; hi = 0;
    for (UINT i = 0; i < W * H; ++i) { lo = fmin(lo, (double)a[i]); hi = fmax(hi, (double)a[i]); }
}

static bool SurfaceSize(IDirect3DDevice9* dev, bool depth, UINT& w, UINT& h, IDirect3DSurface9** same)
{
    IDirect3DSurface9* s = NULL;
    HRESULT hr = depth ? dev->GetDepthStencilSurface(&s) : dev->GetRenderTarget(0, &s);
    if (FAILED(hr) || !s) return false;
    D3DSURFACE_DESC d = {};
    s->GetDesc(&d);
    w = d.Width; h = d.Height;
    if (same) *same = s;
    s->Release();
    return true;
}

static void Draw(IDirect3DDevice9* dev, bool depthTest)
{
    dev->BeginScene();
    SceneShapes(dev, depthTest);
    dev->EndScene();
}

static void ScaleChecks(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS pp)
{
    static float native[W * H], easu[W * H], sharp[W * H], linear[W * H];
    g_tone = g_grade = g_bloom = g_exposure = 0;
    g_sharpen = 0; g_outline = 0;

    printf("render scale: the redirect\n");
    Check("hooked", RenderScale_HookDevice(dev), 1);
    IDirect3DSurface9* bb = NULL, *ds = NULL, *cur = NULL;
    dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    dev->GetDepthStencilSurface(&ds);
    dev->BeginScene(); dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0); dev->EndScene();
    Draw(dev, true);
    Grab(dev, native);

    RenderScale_SetScale(1.0f);
    Check("100 %: nothing is redirected", !RenderScale_Begin(dev) && !RenderScale_Active(), 0);
    RenderScale_SetScale(0.67f);
    Check("redirected", RenderScale_Begin(dev), RenderScale_Active());
    UINT w = 0, h = 0, dw = 0, dh = 0;
    IDirect3DSurface9* scene = NULL, *sceneDepth = NULL;
    SurfaceSize(dev, false, w, h, &scene);
    SurfaceSize(dev, true, dw, dh, &sceneDepth);
    Check("colour and depth are scaled", w == (UINT)(W * 0.67f + 0.5f) && dw == w && dh == h, w);
    Check("RenderScale_IsWorldTarget: the scaled target", RenderScale_IsWorldTarget(dev, scene), 1);
    Check("ClientDepth: the scaled depth maps to the client's", RenderScale_ClientDepth(sceneDepth) == ds, 0);

    // the client puts its cached pointers back
    dev->SetRenderTarget(0, bb);
    dev->SetDepthStencilSurface(ds);
    dev->GetRenderTarget(0, &cur);
    Check("the client's back buffer gives the scaled target", cur == scene, 0);
    cur->Release();
    dev->GetDepthStencilSurface(&cur);
    Check("and its depth the scaled depth", cur == sceneDepth, 0);
    cur->Release();

    // a texture target of the client's (shadow map, portrait): full depth stays
    IDirect3DTexture9* tex = NULL;
    IDirect3DSurface9* texS = NULL;
    dev->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &tex, NULL);
    tex->GetSurfaceLevel(0, &texS);
    dev->SetRenderTarget(0, texS);
    dev->SetDepthStencilSurface(ds);
    dev->GetDepthStencilSurface(&cur);
    Check("a texture target keeps the full depth", cur == ds, 0);
    cur->Release();
    dev->SetRenderTarget(0, bb);
    dev->SetDepthStencilSurface(ds);

    D3DVIEWPORT9 full = { 0, 0, W, H, 0.0f, 1.0f }, got = {};
    RenderScale_ClientViewport(dev, &full);
    dev->GetViewport(&got);
    Check("the client's full viewport is scaled", got.Width == w && got.Height == h, got.Width);
    D3DVIEWPORT9 part = { 64, 32, 128, 64, 0.0f, 1.0f };
    RenderScale_ClientViewport(dev, &part);
    dev->GetViewport(&got);
    Check("and a part of it", got.X == 43 && got.Width == 86, got.Width);
    RECT sc = { 0, 0, (LONG)W, (LONG)H }, scGot = {};
    dev->SetScissorRect(&sc);
    dev->GetScissorRect(&scGot);
    Check("and its scissor rectangle", scGot.right == (LONG)w && scGot.bottom == (LONG)h, scGot.right);
    RenderScale_ClientViewport(dev, &full);

    Draw(dev, true);
    // the client's screen copy: the whole "back buffer" into its own texture
    dev->SetRenderTarget(0, bb);
    Check("its screen copy succeeds", SUCCEEDED(dev->StretchRect(bb, &sc, texS, NULL, D3DTEXF_NONE)), 0);
    dev->SetRenderTarget(0, texS);
    dev->SetDepthStencilSurface(ds);
    Grab(dev, linear);                                  // the scaled picture, stretched bilinearly
    dev->SetRenderTarget(0, bb);
    dev->SetDepthStencilSurface(ds);
    Check("the copy holds the world", MeanError(linear, native) < 0.03, MeanError(linear, native));

    printf("render scale: FSR\n");
    g_sharpen = 0;
    dev->BeginScene();
    bool drew = Upscale(dev);
    dev->EndScene();
    Check("EASU drew", drew, drew);
    Check("redirect ended", !RenderScale_Active(), 0);
    dev->GetRenderTarget(0, &cur);
    Check("back buffer is back", cur == bb, 0);
    cur->Release();
    dev->GetDepthStencilSurface(&cur);
    Check("full depth is back", cur == ds, 0);
    cur->Release();
    Grab(dev, easu);
    Check("EASU is closer to the full-size render than a bilinear stretch",
          MeanError(easu, native) < MeanError(linear, native), MeanError(easu, native) / MeanError(linear, native));
    double nlo, nhi, lo, hi;
    Range(native, nlo, nhi);
    Range(easu, lo, hi);
    Check("EASU: no overshoot past the darkest and lightest input", lo >= nlo - 1.5 / 255 && hi <= nhi + 1.5 / 255,
          fmax(nlo - lo, hi - nhi));
    Check("EASU: the flat strip stays flat (<= 1/255)", MaxDiffRows(native, easu, 0, 20) <= 1.01 / 255.0,
          MaxDiffRows(native, easu, 0, 20));
    Check("depth test held in the scaled target (square dark at its middle)",
          easu[(int)(H * 0.325f) * W + (int)(W * 0.725f)] < 0.45f, easu[(int)(H * 0.325f) * W + (int)(W * 0.725f)]);

    g_sharpen = 1; g_sharpenAmount = 0.6f;
    RenderScale_Begin(dev);
    RenderScale_ClientViewport(dev, &full);
    Draw(dev, true);
    dev->BeginScene();
    drew = Upscale(dev);
    dev->EndScene();
    Grab(dev, sharp);
    Check("EASU + RCAS drew", drew && g_upTex != NULL, drew);
    double eEasu = 0, eSharp = 0;                        // edge contrast: mean |step| to the right neighbour
    for (UINT y = 0; y < H; ++y)
        for (UINT x = 0; x + 1 < W; ++x) {
            double a = easu[y * W + x + 1] - easu[y * W + x], b = sharp[y * W + x + 1] - sharp[y * W + x];
            eEasu += a * a;
            eSharp += b * b;
        }
    Check("RCAS sharpens (squared gradients up)", eSharp > eEasu * 1.02, eSharp / eEasu);
    Range(sharp, lo, hi);
    // (RCAS keeps inside 0..1, not inside the neighbours' range: a hard edge rings a little)
    Check("RCAS: edge ringing stays small (< 0.1 past the input range)", lo >= nlo - 0.1 && hi <= nhi + 0.1,
          fmax(nlo - lo, hi - nhi));
    Check("RCAS: the flat strip stays flat (<= 1/255)", MaxDiffRows(native, sharp, 0, 20) <= 1.01 / 255.0,
          MaxDiffRows(native, sharp, 0, 20));

    printf("render scale: the post pass and the outline on the scaled frame\n");
    g_tone = 1;
    RenderScale_Begin(dev);
    Draw(dev, true);
    dev->BeginScene();
    drew = RunPass(dev, true, false);
    bool up = Upscale(dev);
    dev->EndScene();
    Check("pass on the scaled frame, then the upscale", drew && up && g_w == w, g_w);
    g_tone = 0;
    {
        // a unit in the middle, drawn through the outline's batch hook while
        // redirected: the mask is scaled, the line lands on the full-size frame
        static float plain[W * H], lined[W * H];
        const ClipVtx q[4] = { { -0.2f, 0.3f, 0.5f, Grey(0.5f) }, { 0.2f, 0.3f, 0.5f, Grey(0.5f) },
                               { 0.2f, -0.3f, 0.5f, Grey(0.5f) }, { -0.2f, -0.3f, 0.5f, Grey(0.5f) } };
        const WORD idx[6] = { 0, 1, 2, 0, 2, 3 };
        IDirect3DVertexBuffer9* vb = NULL; IDirect3DIndexBuffer9* ib = NULL; void* m = NULL;
        dev->CreateVertexBuffer(sizeof(q), 0, D3DFVF_XYZ | D3DFVF_DIFFUSE, D3DPOOL_MANAGED, &vb, NULL);
        dev->CreateIndexBuffer(sizeof(idx), 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, NULL);
        vb->Lock(0, 0, &m, 0); memcpy(m, q, sizeof(q)); vb->Unlock();
        ib->Lock(0, 0, &m, 0); memcpy(m, idx, sizeof(idx)); ib->Unlock();
        for (int lines = 0; lines < 2; ++lines) {
            RenderScale_Begin(dev);
            Draw(dev, true);
            dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
            dev->SetStreamSource(0, vb, 0, sizeof(ClipVtx));
            dev->SetIndices(ib);
            g_nextDrawIdx = (DrawIdx_t)(*(void***)dev)[kVtDrawIdx];
            g_curClass = 0;
            dev->BeginScene();
            OutlineDraw(dev, D3DPT_TRIANGLELIST, 0, 0, 4, 0, 2);
            g_curClass = -1;
            if (lines)
                Check("outline: the mask is the scaled target's size", g_maskUsed && g_maskW == w && g_maskH == h,
                      g_maskW);
            Upscale(dev);
            if (lines) OutlineComposite(dev);
            dev->EndScene();
            Grab(dev, lines ? lined : plain);
            OutlineEndFrame();
        }
        double line = 0;
        for (UINT x = 96; x < 104; ++x) line = fmax(line, (double)(lined[101 * W + x] - plain[101 * W + x]));   // (over the dark ground)
        Check("outline: the line is drawn on the full-size frame, beside the unit", line > 0.2, line);
        Check("outline: the unit's middle untouched", fabs(lined[80 * W + 128] - plain[80 * W + 128]) <= 1.0f / 255,
              lined[80 * W + 128]);
        dev->SetStreamSource(0, NULL, 0, 0); dev->SetIndices(NULL);
        vb->Release(); ib->Release();
    }

    printf("render scale: left open, and Reset in the middle\n");
    RenderScale_Begin(dev);
    dev->BeginScene();
    RenderScale_End(true);                               // the world left before its end
    dev->EndScene();
    Check("the fallback stretch ends the redirect", !RenderScale_Active(), 0);
    RenderScale_Begin(dev);
    bb->Release(); ds->Release(); texS->Release(); tex->Release();
    HRESULT hr = dev->Reset(&pp);
    Check("Reset succeeds in the middle of a redirect", SUCCEEDED(hr) && !RenderScale_Active(), hr);
    Check("and the next world redirects again", RenderScale_Begin(dev), 1);
    RenderScale_End(false);
    RenderScale_SetScale(1.0f);
    RenderScale_Begin(dev);                              // gives the targets back
    Check("Reset after giving them back", SUCCEEDED(dev->Reset(&pp)), 0);
}

int main()
{
    g_sharpenAmount = 0.6f; g_edgeMin = 0.05f; g_subpix = 0.75f;
    g_tone = g_grade = g_bloom = g_exposure = 0;     // the AA checks first, grading on its own below
    HWND wnd = CreateWindowA("STATIC", "postfx test", WS_POPUP, 0, 0, W, H, NULL, NULL, NULL, NULL);
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {};
    pp.BackBufferWidth = W; pp.BackBufferHeight = H; pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow = wnd; pp.Windowed = TRUE;
    pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DDevice9* dev = NULL;
    if (!d3d || FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd,
                                         D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev))) {
        printf("no Direct3D 9 HAL device\n");
        return 2;
    }
    static float before[W * H], after[W * H];

    printf("AA (hard shallow edge)\n");
    dev->BeginScene(); SceneEdge(dev); dev->EndScene();
    Grab(dev, before);
    bool drew = Pass(dev, true, false);
    Grab(dev, after);
    Check("pass drew", drew, drew);
    int hardBefore = 0, colsSoft = 0, levels = 0;
    bool seen[256] = {};
    for (UINT x = 4; x < W - 4; ++x) {
        bool soft = false;
        for (UINT y = 60; y < 105; ++y) {
            float b = before[y * W + x], a = after[y * W + x];
            if (b > 0.15f && b < 0.75f) ++hardBefore;
            if (a > 0.15f && a < 0.75f) {
                soft = true;
                int q = (int)(a * 255.0f + 0.5f);
                if (!seen[q]) { seen[q] = true; ++levels; }
            }
        }
        if (soft) ++colsSoft;
    }
    Check("before: the edge is hard (no in-between pixels)", hardBefore == 0, hardBefore);
    Check("after: most columns have an in-between pixel on the edge", colsSoft >= (int)(W - 8) * 3 / 4, colsSoft);
    Check("after: the steps are graded (>= 6 distinct shades)", levels >= 6, levels);
    double flatAA = fmax(MaxDiffRows(before, after, 0, 55), MaxDiffRows(before, after, 110, H));
    Check("flat areas unchanged (<= 1/255)", flatAA <= 1.01 / 255.0, flatAA);

    printf("sharpen only (faint detail + hard step)\n");
    dev->BeginScene(); SceneDetail(dev); dev->EndScene();
    Grab(dev, before);
    drew = Pass(dev, false, true);
    Grab(dev, after);
    double devB = 0, devA = 0;
    for (UINT yy = 50; yy < 110; ++yy)
        for (UINT x = 50; x < 90; ++x) {
            devB += fabs(before[yy * W + x] - 0.5);
            devA += fabs(after[yy * W + x] - 0.5);
        }
    devB /= 60 * 40; devA /= 60 * 40;
    double lo = 1, hi = 0;
    for (UINT yy = 0; yy < H; ++yy)
        for (UINT x = 170; x < 190; ++x) { lo = fmin(lo, after[yy * W + x]); hi = fmax(hi, after[yy * W + x]); }
    Check("pass drew", drew, drew);
    Check("before: the checker is there (mean |l - 0.5| ~ 0.05)", devB > 0.04 && devB < 0.06, devB);
    Check("faint detail gains contrast (>= 1.4x)", devA >= devB * 1.4, devA / devB);
    Check("hard step: no dark halo", lo >= 0.2 - 1.5 / 255.0, lo);
    Check("hard step: no light halo", hi <= 0.8 + 1.5 / 255.0, hi);
    double flat = fmax(fmax(MaxDiffRows(before, after, 0, H, 0, 30), MaxDiffRows(before, after, 0, H, 130, 170)),
                       MaxDiffRows(before, after, 0, H, 200, W));
    Check("flat areas unchanged (<= 1/255)", flat <= 1.01 / 255.0, flat);

    printf("sharpen only (detail 3 px wide, a magnified texture)\n");
    dev->BeginScene(); SceneDetailWide(dev); dev->EndScene();
    Grab(dev, before);
    drew = Pass(dev, false, true);
    Grab(dev, after);
    devB = 0; devA = 0;
    for (UINT yy = 50; yy < 110; ++yy)
        for (UINT x = 50; x < 90; ++x) {
            devB += fabs(before[yy * W + x] - 0.5);
            devA += fabs(after[yy * W + x] - 0.5);
        }
    devB /= 60 * 40; devA /= 60 * 40;
    Check("pass drew", drew, drew);
    Check("wide detail gains contrast (>= 1.3x)", devA >= devB * 1.3, devA / devB);

    printf("anti-aliasing, then sharpening (both on)\n");
    dev->BeginScene(); SceneDetailWide(dev); dev->EndScene();
    Grab(dev, before);
    drew = Pass(dev, true, true);
    Grab(dev, after);
    devA = 0;
    for (UINT yy = 50; yy < 110; ++yy)
        for (UINT x = 50; x < 90; ++x) devA += fabs(after[yy * W + x] - 0.5);
    devA /= 60 * 40;
    Check("pass drew", drew, drew);
    Check("detail still gains contrast with the AA on (>= 1.15x)", devA >= devB * 1.15, devA / devB);

    printf("both off\n");
    dev->BeginScene(); SceneEdge(dev); dev->EndScene();
    Grab(dev, before);
    drew = Pass(dev, false, false);
    Grab(dev, after);
    Check("no draw", !drew, drew);
    Check("image unchanged", MaxDiffRows(before, after, 0, H) == 0, MaxDiffRows(before, after, 0, H));

    printf("tone curve alone\n");
    g_tone = 1;
    dev->BeginScene();
    BeginScene(dev, 0.5f);
    Quad(dev, 0, 0, 80, (float)H, (float)H, 0, Grey(0.25f), Grey(0.25f));
    Quad(dev, 176, 0, (float)W, (float)H, (float)H, 0, Grey(0.75f), Grey(0.75f));
    dev->EndScene();
    Grab(dev, before);
    drew = Pass(dev, false, false);
    Grab(dev, after);
    Check("pass drew", drew, drew);
    Check("0.25 darkens", after[80 * W + 40] < before[80 * W + 40] - 2.0f / 255, after[80 * W + 40]);
    Check("0.5 stays (<= 3/255)", fabs(after[80 * W + 128] - before[80 * W + 128]) <= 3.0f / 255,
          after[80 * W + 128]);
    Check("0.75 brightens", after[80 * W + 216] > before[80 * W + 216] + 2.0f / 255, after[80 * W + 216]);
    g_tone = 0;

    printf("bloom\n");
    g_bloom = 1; g_bloomAmount = 1.0f;
    dev->BeginScene();
    BeginScene(dev, 0.1f);
    Quad(dev, 120, 72, 136, 88, 88, 72, Grey(1.0f), Grey(1.0f));
    dev->EndScene();
    Grab(dev, before);
    drew = Pass(dev, false, false);
    Grab(dev, after);
    Check("pass drew", drew, drew);
    Check("bloom levels made", g_blN >= 4, g_blN);
    Check("ground 8 px from the square brightens", after[80 * W + 144] > before[80 * W + 144] + 3.0f / 255,
          after[80 * W + 144] - before[80 * W + 144]);
    Check("ground 24 px away brightens less", after[80 * W + 160] - before[80 * W + 160] <
          after[80 * W + 144] - before[80 * W + 144], after[80 * W + 160] - before[80 * W + 160]);
    Check("far corner nearly unchanged (<= 3/255)", fabs(after[4 * W + 4] - before[4 * W + 4]) <= 3.0f / 255,
          after[4 * W + 4] - before[4 * W + 4]);
    g_bloom = 0;

    printf("auto exposure\n");
    g_exposure = 1;
    dev->BeginScene(); BeginScene(dev, 0.7f); dev->EndScene();
    Grab(dev, before);
    drew = Pass(dev, false, false);
    Grab(dev, after);
    Check("pass drew", drew, drew);
    Check("first frame unchanged (<= 2/255)", fabs(after[80 * W + 128] - before[80 * W + 128]) <= 2.0f / 255,
          after[80 * W + 128]);
    dev->BeginScene(); BeginScene(dev, 0.2f); dev->EndScene();
    Grab(dev, before);
    Pass(dev, false, false);
    Grab(dev, after);
    Check("a sudden dark frame starts darker", after[80 * W + 128] < before[80 * W + 128] - 0.04f,
          after[80 * W + 128]);
    g_expDarkSec = 0.05f;
    for (int i = 0; i < 12; ++i) {
        Sleep(30);
        dev->BeginScene(); BeginScene(dev, 0.2f); dev->EndScene();
        Pass(dev, false, false);
    }
    Grab(dev, after);
    Check("then settles back (<= 3/255)", fabs(after[80 * W + 128] - before[80 * W + 128]) <= 3.0f / 255,
          after[80 * W + 128]);
    g_expDarkSec = 1.2f;

    printf("brightness and contrast alone\n");
    g_exposure = 0;                    // left on by the check above
    g_brightness = 90.0f;              // +0.2
    dev->BeginScene(); BeginScene(dev, 0.4f); dev->EndScene();
    Grab(dev, before);
    drew = Pass(dev, false, false);
    Grab(dev, after);
    Check("pass drew", drew, drew);
    Check("brightness 90 adds 0.2", fabs(after[80 * W + 128] - before[80 * W + 128] - 0.2f) <= 3.0f / 255,
          after[80 * W + 128] - before[80 * W + 128]);
    g_brightness = 50.0f; g_userContrast = 100.0f;     // 1.5x around 0.5
    dev->BeginScene(); BeginScene(dev, 0.7f); dev->EndScene();
    Pass(dev, false, false);
    Grab(dev, after);
    Check("contrast 100 takes 0.7 to 0.8", fabs(after[80 * W + 128] - 0.8f) <= 3.0f / 255, after[80 * W + 128]);
    g_userContrast = 50.0f;

    printf("outline: the mask draw and the line\n");
    {
        g_tone = g_grade = g_bloom = g_exposure = 0;
        float lineOf[2] = { 0, 0 };
        struct V { float x, y, z, rhw; DWORD c; };
        const V q[4] = { { 100, 50, 0.5f, 1, Grey(0.5f) }, { 156, 50, 0.5f, 1, Grey(0.5f) },
                         { 156, 110, 0.5f, 1, Grey(0.5f) }, { 100, 110, 0.5f, 1, Grey(0.5f) } };
        const WORD idx[6] = { 0, 1, 2, 0, 2, 3 };
        IDirect3DVertexBuffer9* vb = NULL; IDirect3DIndexBuffer9* ib = NULL; void* m = NULL;
        dev->CreateVertexBuffer(sizeof(q), 0, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, D3DPOOL_MANAGED, &vb, NULL);
        dev->CreateIndexBuffer(sizeof(idx), 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, NULL);
        vb->Lock(0, 0, &m, 0); memcpy(m, q, sizeof(q)); vb->Unlock();
        ib->Lock(0, 0, &m, 0); memcpy(m, idx, sizeof(idx)); ib->Unlock();
        // the unit as the target, then as the mouseover
        for (int cls = 0; cls < 2; ++cls) {
        dev->BeginScene(); BeginScene(dev, 0.25f); dev->EndScene();   // background, no unit yet
        Grab(dev, before);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        dev->SetPixelShader(NULL); dev->SetVertexShader(NULL);
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        dev->SetStreamSource(0, vb, 0, sizeof(V));
        dev->SetIndices(ib);
        g_nextDrawIdx = (DrawIdx_t)(*(void***)dev)[kVtDrawIdx];
        g_curClass = cls;
        dev->BeginScene();
        OutlineDraw(dev, D3DPT_TRIANGLELIST, 0, 0, 4, 0, 2);
        g_curClass = -1;
        DWORD zw = 0; dev->GetRenderState(D3DRS_ZWRITEENABLE, &zw);
        IDirect3DSurface9* rtNow = NULL, *bbNow = NULL;
        dev->GetRenderTarget(0, &rtNow); dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bbNow);
        Check("mask drawn", g_maskUsed, g_maskUsed);
        Check("target and states back after the mask draw", rtNow == bbNow && zw == TRUE, zw);
        rtNow->Release(); bbNow->Release();
        OutlineComposite(dev);
        dev->EndScene();
        Grab(dev, after);
        if (cls == 0) Check("line just outside the unit", after[80 * W + 99] > before[80 * W + 99] + 0.2f,
              after[80 * W + 99]);
        Check("unit itself not painted", fabs(after[80 * W + 128] - 0.5f) <= 2.0f / 255, after[80 * W + 128]);
        Check("nothing 6 px away", fabs(after[80 * W + 94] - before[80 * W + 94]) <= 1.0f / 255, after[80 * W + 94]);
        lineOf[cls] = after[80 * W + 99] - before[80 * W + 99];
        OutlineEndFrame();
        }
        Check("the mouseover's line is fainter than the target's", lineOf[1] > 0.3f && lineOf[1] < lineOf[0] * 0.95f,
              lineOf[1]);
        dev->SetStreamSource(0, NULL, 0, 0); dev->SetIndices(NULL);
        vb->Release(); ib->Release();
    }

    printf("state restored (everything on)\n");
    g_tone = g_grade = g_bloom = g_exposure = 1; g_bloomAmount = 0.5f;
    dev->BeginScene(); SceneEdge(dev); dev->EndScene();
    D3DVIEWPORT9 vp0 = { 10, 12, 100, 90, 0.25f, 0.75f };
    dev->SetViewport(&vp0);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_CW);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    drew = Pass(dev, true, true);
    D3DVIEWPORT9 vp1; dev->GetViewport(&vp1);
    DWORD z, ab, cull, cw, addr, fvf;
    dev->GetRenderState(D3DRS_ZENABLE, &z);
    dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &ab);
    dev->GetRenderState(D3DRS_CULLMODE, &cull);
    dev->GetRenderState(D3DRS_COLORWRITEENABLE, &cw);
    dev->GetSamplerState(0, D3DSAMP_ADDRESSU, &addr);
    dev->GetFVF(&fvf);
    IDirect3DBaseTexture9* t0 = NULL; dev->GetTexture(0, &t0);
    IDirect3DPixelShader9* ps = NULL; dev->GetPixelShader(&ps);
    Check("pass drew", drew, drew);
    Check("viewport back", memcmp(&vp0, &vp1, sizeof(vp0)) == 0, vp1.X);
    Check("render states back", z == D3DZB_TRUE && ab == TRUE && cull == D3DCULL_CW && cw == 0xF, cull);
    Check("sampler state back", addr == D3DTADDRESS_WRAP, addr);
    Check("FVF back", fvf == (D3DFVF_XYZRHW | D3DFVF_DIFFUSE), fvf);
    Check("texture 0 and pixel shader back (none)", t0 == NULL && ps == NULL, 0);
    if (t0) t0->Release();
    if (ps) ps->Release();

    printf("reset\n");
    HRESULT hr = dev->Reset(&pp);
    Check("Reset succeeds after a pass", SUCCEEDED(hr), hr);
    Check("frame copy released", g_tex == NULL, 0);
    Check("bloom and exposure targets released", g_bl[0] == NULL && g_lum == NULL && g_ad[0] == NULL, 0);
    dev->BeginScene(); SceneEdge(dev); dev->EndScene();
    drew = Pass(dev, true, true);
    Check("pass draws again after Reset", drew, drew);

    ScaleChecks(dev, pp);

    ReleaseAll();
    dev->Release();
    d3d->Release();
    DestroyWindow(wnd);
    printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
