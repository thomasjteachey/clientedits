// materials_offline_test.cpp - runs materials.cpp's real shaders and pass on a
// real Direct3D 9 device (hidden window), no game needed.
//
// The scene: a flat wall facing the camera over the bottom three quarters of
// the frame (INTZ depth), the top quarter cleared (sky). Its colour is a soft
// vertical stripe pattern on the left half (grey 0.45 + 0.2 sin(2 pi x / 16))
// and flat grey 0.45 on the right half.
//
// Checks:
//   bumps    the light comes from the left: where the stripes brighten toward
//            +x (the "slope" faces the light) the pixel gets brighter, where they
//            darken it gets darker; the flat half does not change (shine 0).
//   sky      the cleared part is never touched.
//   shine    light from behind the camera: the flat wall gains a sheen; light
//            from behind the wall: none.
//   far      the same wall 200 yd away (fade 40..120): unchanged.
//   off      bumps 0, shine 0: unchanged everywhere.
//   state    render states, depth buffer, target, shaders are back afterwards.
//   reset    Reset succeeds (the colour copy is released by our Reset hook).
//   maps     phase 2 (normalmaps.cpp, scripts\normalmaps_offline_part.cpp): names,
//            BLP loading, generated maps, the shader patch, the G-buffer written
//            by a wall drawn through the draw hooks' path, and the pass reading
//            it: a FLAT grey wall whose texture has stripes gets the stripes'
//            bumps from the map alone.
//
// Build + run: scripts\materials_offline_test.bat
#include "../src/materials.cpp"
void FrameCheck_Enter(IDirect3DDevice9*, int, bool) {}       // framecheck.inl (in lighting.cpp)
void FrameCheck_Leave(IDirect3DDevice9*, int) {}
void GfxOptions_Poll() {}          // gfxoptions.cpp: the page's CVars (no client here)
#pragma comment(lib, "d3d9.lib")
#pragma comment(lib, "user32.lib")

static const UINT W = 128, H = 64;
typedef void (*CheckFn)(const char* what, bool ok, double v);
bool NM_Setup(IDirect3DDevice9* dev, CheckFn check);
void NM_NewFrame();
bool NM_DrawWall(IDirect3DDevice9* dev, IDirect3DSurface9* rt, IDirect3DSurface9* ds, UINT W, UINT H, float zb,
                 float grey, bool textured);
void NM_ReadGbuf(IDirect3DDevice9* dev, UINT x, UINT y, float out[4]);
bool NM_StateBack(IDirect3DDevice9* dev);
bool NM_DrawLayered(IDirect3DDevice9* dev, IDirect3DSurface9* rt, IDirect3DSurface9* ds, UINT W, UINT H, float zb,
                    float weight);
void NM_Release();
bool NM_GBufferReleased();
static int g_failures = 0;

static void Check(const char* what, bool ok, double v)
{
    printf("  [%s] %-66s v=%.3f\n", ok ? "PASS" : "FAIL", what, v);
    if (!ok) ++g_failures;
}

static float ReadPixel(IDirect3DDevice9* dev, IDirect3DSurface9* rt, UINT x, UINT y, int ch = 1)
{
    D3DSURFACE_DESC d;
    rt->GetDesc(&d);
    IDirect3DSurface9* sys = NULL;
    dev->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &sys, NULL);
    dev->GetRenderTargetData(rt, sys);
    D3DLOCKED_RECT lr;
    float v = -1;
    if (SUCCEEDED(sys->LockRect(&lr, NULL, D3DLOCK_READONLY))) {
        v = ((BYTE*)lr.pBits + y * lr.Pitch)[x * 4 + ch] / 255.0f;   // B G R A
        sys->UnlockRect();
    }
    sys->Release();
    return v;
}

static float Stripe(UINT x)
{
    return x < W / 2 ? 0.45f + 0.2f * sinf(6.2831853f * (x + 0.5f) / 16.0f) : 0.45f;
}

struct QVtx { float x, y, z, rhw; DWORD c; };

static IDirect3DTexture9* g_intz = NULL;
static IDirect3DSurface9* g_ds = NULL;
static IDirect3DTexture9* g_rtTex = NULL;
static IDirect3DSurface9* g_rt = NULL;
static MatInputs g_in;

// depth: the wall at view z `wall` below row H/4, the sky above; colour: the stripes
static void Scene(IDirect3DDevice9* dev, float wall)
{
    dev->SetRenderTarget(0, g_rt);
    dev->SetDepthStencilSurface(g_ds);
    D3DVIEWPORT9 vp = { 0, 0, W, H, 0, 1 };
    dev->SetViewport(&vp);
    dev->SetVertexShader(NULL); dev->SetPixelShader(NULL);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF336699, 1.0f, 0);
    float zb = g_in.depthA + g_in.depthB / wall;
    dev->BeginScene();
    for (UINT x = 0; x < W; ++x) {
        int g = (int)(Stripe(x) * 255.0f + 0.5f);
        DWORD c = D3DCOLOR_XRGB(g, g, g);
        QVtx q[4] = { { (float)x, H / 4.0f, zb, 1, c }, { x + 1.0f, H / 4.0f, zb, 1, c },
                      { (float)x, (float)H, zb, 1, c }, { x + 1.0f, (float)H, zb, 1, c } };
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(QVtx));
    }
    dev->EndScene();
}

static bool Pass(IDirect3DDevice9* dev)
{
    D3DSURFACE_DESC dd;
    g_ds->GetDesc(&dd);
    dev->BeginScene();
    bool ok = RenderMaterials(dev, g_ds, g_intz, dd, g_rt, g_in);
    dev->EndScene();
    return ok;
}

static void SetLight(float x, float y, float z)
{
    float l = sqrtf(x * x + y * y + z * z);
    g_in.lightV[0] = x / l; g_in.lightV[1] = y / l; g_in.lightV[2] = z / l;
}

static void Tests(IDirect3DDevice9* dev)
{
    if (FAILED(dev->CreateTexture(W, H, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &g_intz, NULL))) {
        Check("INTZ depth texture (needed for the pass)", false, 0);
        return;
    }
    g_intz->GetSurfaceLevel(0, &g_ds);
    dev->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_rtTex, NULL);
    g_rtTex->GetSurfaceLevel(0, &g_rt);

    // a GL-style projection (rows): ndc.x = vx/vz * p0, z_ndc = p10 + p14 / vz
    const float n = 0.5f, f = 1000.0f;
    float proj[16] = {};
    proj[0] = 1.0f; proj[5] = 2.0f; proj[10] = (f + n) / (f - n); proj[11] = 1; proj[14] = -2 * f * n / (f - n);
    g_in.vp.X = 0; g_in.vp.Y = 0; g_in.vp.Width = W; g_in.vp.Height = H; g_in.vp.MinZ = 0; g_in.vp.MaxZ = 1;
    memcpy(g_in.proj, proj, sizeof(proj));
    g_in.depthA = (1 + proj[10]) * 0.5f;
    g_in.depthB = proj[14] * 0.5f;
    g_in.farLimit = 1e5f;
    for (int i = 0; i < 3; ++i) { g_in.lightCol[i] = 0.7f; g_in.ambCol[i] = 0.3f; }
    g_in.specWeight = 1.0f;

    g_failed = false; g_debug = 0; g_fadeStart = 40; g_fadeEnd = 120; g_maxGain = 1.6f;
    g_bumpScale = 0.025f; g_roughScale = 6.0f;
    const UINT row = H * 3 / 4;

    // bumps: light from the left (and toward the camera), shine off
    g_bumps = 2.0f; g_shine = 0.0f;
    SetLight(-0.6f, 0.0f, -0.8f);
    Scene(dev, 2.0f);
    bool ok = Pass(dev);
    Check("pass objects made, pass ran", ok, ok);
    // stripes rise toward +x around x = 16k (sin' > 0), fall around x = 16k + 8
    float riseGain = 0, fallGain = 0;
    for (UINT k = 0; k < 4; ++k) {
        UINT xr = 16 * k, xf = 16 * k + 8;
        riseGain += ReadPixel(dev, g_rt, xr, row) / Stripe(xr);
        fallGain += ReadPixel(dev, g_rt, xf, row) / Stripe(xf);
    }
    riseGain /= 4; fallGain /= 4;
    Check("bumps: the side of a stripe facing the light brightens", riseGain > 1.02f, riseGain);
    Check("bumps: the side facing away darkens", fallGain < 0.98f, fallGain);
    float flatMax = 0;
    for (UINT x = W / 2 + 2; x < W - 1; x += 3)
        flatMax = fmaxf(flatMax, fabsf(ReadPixel(dev, g_rt, x, row) - 0.45f));
    Check("bumps: the flat half is unchanged", flatMax < 2.5f / 255.0f, flatMax);
    float sky = ReadPixel(dev, g_rt, W / 2, 2, 0);
    Check("sky: untouched", fabsf(sky - 0x99 / 255.0f) < 0.5f / 255.0f, sky);

    // the state block put the game's state back
    DWORD z = 0, blend = 1, cw = 0;
    dev->GetRenderState(D3DRS_ZENABLE, &z);
    dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    dev->GetRenderState(D3DRS_COLORWRITEENABLE, &cw);
    IDirect3DSurface9* curDs = NULL; IDirect3DSurface9* curRt = NULL;
    dev->GetDepthStencilSurface(&curDs); dev->GetRenderTarget(0, &curRt);
    IDirect3DPixelShader9* ps = NULL; dev->GetPixelShader(&ps);
    Check("state: z test, blend, colour mask, depth buffer, target, shader back",
          z == TRUE && blend == FALSE && cw == 0xF && curDs == g_ds && curRt == g_rt && ps == NULL, z);
    if (curDs) curDs->Release(); if (curRt) curRt->Release(); if (ps) ps->Release();

    // shine: light from behind the camera onto the flat half
    g_bumps = 1.0f; g_shine = 1.0f;
    SetLight(0.0f, 0.0f, -1.0f);
    Scene(dev, 2.0f);
    Pass(dev);
    // at the middle of the highlight (straight ahead of the camera): about
    // F0 0.04 x (64 + 8) / 8 pi x light 0.7 = +0.056
    float lit = ReadPixel(dev, g_rt, W / 2 + 4, H / 2 + 1);
    Check("shine: the flat wall facing the light gains a sheen", lit > 0.45f + 0.03f, lit);
    float off = ReadPixel(dev, g_rt, W - 4, H - 4);
    Check("shine: the sheen falls off away from the highlight", off < lit - 0.02f, off);
    SetLight(0.0f, 0.0f, 1.0f);
    Scene(dev, 2.0f);
    Pass(dev);
    float away = ReadPixel(dev, g_rt, W * 3 / 4, row);
    Check("shine: none with the light behind the wall", fabsf(away - 0.45f) < 2.5f / 255.0f, away);

    // far: the same wall 200 yd away, past the fade
    g_bumps = 2.0f; g_shine = 2.0f;
    SetLight(-0.6f, 0.0f, -0.8f);
    Scene(dev, 200.0f);
    Pass(dev);
    float farDiff = 0;
    for (UINT x = 1; x < W - 1; x += 3)
        farDiff = fmaxf(farDiff, fabsf(ReadPixel(dev, g_rt, x, row) - Stripe(x)));
    Check("far: past FadeEnd nothing changes", farDiff < 2.5f / 255.0f, farDiff);

    // off: bumps 0, shine 0
    g_bumps = 0.0f; g_shine = 0.0f;
    Scene(dev, 2.0f);
    Pass(dev);
    float offDiff = 0;
    for (UINT x = 1; x < W - 1; x += 3)
        offDiff = fmaxf(offDiff, fabsf(ReadPixel(dev, g_rt, x, row) - Stripe(x)));
    Check("off: bumps 0 and shine 0 leave the frame unchanged", offDiff < 2.5f / 255.0f, offDiff);

    printf("normal maps:\n");
    if (NM_Setup(dev, Check)) {
        float zb = g_in.depthA + g_in.depthB / 2.0f;
        dev->SetRenderTarget(0, g_rt);
        dev->SetDepthStencilSurface(g_ds);
        dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF336699, 1.0f, 0);
        NM_NewFrame();
        bool hooked = NM_DrawWall(dev, g_rt, g_ds, W, H, zb, 0.45f, true);
        Check("draw: an opaque world draw takes the G-buffer path", hooked, hooked);
        Check("draw: RT1, the game's shader and the map stage are back afterwards", NM_StateBack(dev), 0);
        float gr[4], gf[4], gs[4];
        NM_ReadGbuf(dev, 33, row, gr);
        NM_ReadGbuf(dev, 49, row, gf);
        NM_ReadGbuf(dev, W / 2, 2, gs);
        Check("draw: G-buffer slope up where the texture brightens toward +x", gr[0] > 0.53f, gr[0]);
        Check("draw: G-buffer slope down where it darkens", gf[0] < 0.47f, gf[0]);
        Check("draw: no slope along y", fabsf(gr[1] - 0.5f) < 0.03f, gr[1]);
        Check("draw: written (a = 1) on the wall, not in the sky", gr[3] > 0.99f && gs[3] < 0.01f, gs[3]);
        float wall = ReadPixel(dev, g_rt, 33, row);
        Check("draw: the colour is the game shader's (flat grey)", fabsf(wall - 0.45f) < 2.5f / 255.0f, wall);

        // the pass on the flat wall: bumps from the map alone
        g_bumps = 2.0f; g_shine = 0.0f;
        SetLight(-0.6f, 0.0f, -0.8f);
        Pass(dev);
        float rg = 0, fg = 0;
        for (UINT k = 0; k < 4; ++k) {
            rg += ReadPixel(dev, g_rt, 32 * k + 1, row) / 0.45f;
            fg += ReadPixel(dev, g_rt, 32 * k + 17, row) / 0.45f;
        }
        rg /= 4; fg /= 4;
        Check("pass: a flat wall's map slope facing the light brightens", rg > 1.02f, rg);
        Check("pass: the slope facing away darkens", fg < 0.98f, fg);
        float skyM = ReadPixel(dev, g_rt, W / 2, 2, 0);
        Check("pass: sky untouched", fabsf(skyM - 0x99 / 255.0f) < 0.5f / 255.0f, skyM);

        // a draw without a map over it (zero variant) marks it unmapped again
        dev->SetRenderTarget(0, g_rt);
        dev->SetDepthStencilSurface(g_ds);
        NM_DrawWall(dev, g_rt, g_ds, W, H, zb, 0.45f, false);
        float gz[4];
        NM_ReadGbuf(dev, 33, row, gz);
        Check("draw: a draw without a map over it clears a (zero variant)", gz[3] < 0.01f, gz[3]);

        // terrain-like layers: the G-buffer follows the shader's own blend
        float g0[4], g1[4], gh[4];
        bool layered = NM_DrawLayered(dev, g_rt, g_ds, W, H, zb, 0.0f);
        Check("layers: a two-layer lrp shader runs its full variant (3 stages' maps)", layered, layered);
        NM_ReadGbuf(dev, 33, row, g0);
        NM_DrawLayered(dev, g_rt, g_ds, W, H, zb, 1.0f);
        NM_ReadGbuf(dev, 33, row, g1);
        NM_DrawLayered(dev, g_rt, g_ds, W, H, zb, 0.5f);
        NM_ReadGbuf(dev, 33, row, gh);
        Check("layers: weight 0 gives layer 0's slope (up)", g0[0] > 0.53f && g0[3] > 0.99f, g0[0]);
        Check("layers: weight 1 gives layer 1's (mirrored: down)", g1[0] < 0.47f && g1[3] > 0.99f, g1[0]);
        Check("layers: half and half cancel out", fabsf(gh[0] - 0.5f) < 0.03f, gh[0]);
        NM_Release();
    }

    dev->SetDepthStencilSurface(NULL);
    dev->SetRenderTarget(0, NULL);
    g_rt->Release(); g_rtTex->Release(); g_ds->Release(); g_intz->Release();
}

int main()
{
    strcpy_s(g_dir, sizeof(g_dir), ".\\");
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) { printf("no Direct3D 9\n"); return 2; }
    HWND wnd = CreateWindowA("STATIC", "materials", WS_OVERLAPPEDWINDOW, 0, 0, W, H, NULL, NULL, NULL, NULL);
    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.BackBufferWidth = W; pp.BackBufferHeight = H; pp.hDeviceWindow = wnd;
    IDirect3DDevice9* dev = NULL;
    if (FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp,
                                 &dev))) {
        printf("no device\n");
        return 2;
    }
    printf("materials:\n");
    Tests(dev);
    printf("reset:\n");
    HRESULT hr = dev->Reset(&pp);
    Check("Reset succeeds (our colour copy released by the chained hook)", SUCCEEDED(hr) && !g_copyTex, hr);
    Check("Reset releases the G-buffer and the generation target", NM_GBufferReleased(), 0);
    dev->Release();
    d3d->Release();
    printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
