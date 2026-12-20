// sky_offline_test.cpp - runs sky.cpp's real pass and shaders on a real
// Direct3D 9 device (hidden window), no game needed.
//
// The frame: top half cleared (sky, nothing drawn), bottom-left ground at view
// z 50, bottom-right ground at view z 900. Camera level, looking along world +x.
// Checks:
//   sky      the sky half is painted with the zone's band colours (the top row
//            toward the "sky top" band, the row by the horizon toward the fog
//            colour), not left at the clear colour;
//   sun      a pixel at the sun is brighter than one away from it; the glow
//            follows the sun to the other side;
//   clouds   with clouds on, the sky varies across a row; off, it is smooth;
//   haze     far ground (900 yd) moves toward the sky colour, near ground (50 yd)
//            barely; haze off leaves the ground alone;
//   stars    at night the sky has points as bright as the game's star alpha
//            says; none at alpha 0 or with [Sky] Stars = 0;
//   skybox   with a skybox active the sky keeps the frame's colour (glow only);
//   indoors  outdoors 0: nothing changes;
//   state    the game's render state, target and depth buffer come back.
//
// Build + run: scripts\sky_offline_test.bat
#include "../src/sky.cpp"
void FrameCheck_Enter(IDirect3DDevice9*, int, bool) {}       // framecheck.inl (in lighting.cpp)
void FrameCheck_Leave(IDirect3DDevice9*, int) {}
#pragma comment(lib, "d3d9.lib")
#pragma comment(lib, "user32.lib")

static const UINT W = 128, H = 64;
static int g_failures = 0;

static void Check(const char* what, bool ok, double v)
{
    printf("  [%s] %-66s v=%.3f\n", ok ? "PASS" : "FAIL", what, v);
    if (!ok) ++g_failures;
}

struct QVtx { float x, y, z, w; };

// B G R A -> r, g, b (0..1)
static void ReadRgb(IDirect3DDevice9* dev, IDirect3DSurface9* rt, UINT x, UINT y, float* rgb)
{
    D3DSURFACE_DESC d;
    rt->GetDesc(&d);
    IDirect3DSurface9* sys = NULL;
    dev->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &sys, NULL);
    dev->GetRenderTargetData(rt, sys);
    D3DLOCKED_RECT lr;
    rgb[0] = rgb[1] = rgb[2] = -1;
    if (SUCCEEDED(sys->LockRect(&lr, NULL, D3DLOCK_READONLY))) {
        BYTE* p = (BYTE*)lr.pBits + y * lr.Pitch + x * 4;
        rgb[0] = p[2] / 255.0f; rgb[1] = p[1] / 255.0f; rgb[2] = p[0] / 255.0f;
        sys->UnlockRect();
    }
    sys->Release();
}

static float Lum(const float* c) { return c[0] * 0.3f + c[1] * 0.5f + c[2] * 0.2f; }
static float Dist(const float* a, const float* b)
{
    return fabsf(a[0] - b[0]) + fabsf(a[1] - b[1]) + fabsf(a[2] - b[2]);
}

static IDirect3DTexture9* g_intz = NULL;
static IDirect3DSurface9* g_ds = NULL;
static IDirect3DTexture9* g_rtTex = NULL;
static IDirect3DSurface9* g_rt = NULL;
static const DWORD kClear = 0xFF202020;

static SkyInputs Inputs()
{
    SkyInputs in = {};
    in.vp.X = 0; in.vp.Y = 0; in.vp.Width = W; in.vp.Height = H; in.vp.MinZ = 0; in.vp.MaxZ = 1;
    const float n = 0.5f, f = 2000.0f;
    in.proj[0] = 1.0f; in.proj[5] = 2.0f; in.proj[10] = (f + n) / (f - n); in.proj[11] = 1;
    in.proj[14] = -2 * f * n / (f - n);
    in.depthA = (1 + in.proj[10]) * 0.5f;
    in.depthB = in.proj[14] * 0.5f;
    in.farLimit = 1e5f;
    // view: x right = world -y, y up = world z, z forward = world +x.
    // rows are world axes: world x -> view (0,0,1), world y -> view (-1,0,0), world z -> view (0,1,0)
    float v[16] = { 0, 0, 1, 0,   -1, 0, 0, 0,   0, 1, 0, 0,   0, 0, 0, 1 };
    memcpy(in.view, v, sizeof(v));
    in.time = 12.0f;
    // sun ahead (world +x), 20 degrees up; moon behind, down
    in.sun[0] = 0.94f; in.sun[1] = 0.0f; in.sun[2] = 0.342f;
    in.moon[0] = -0.9f; in.moon[1] = 0.0f; in.moon[2] = -0.43f;
    for (int i = 0; i < kBandCount; ++i) in.bands[i] = 0xFF808080;
    in.bands[kBandAmbient] = 0xFF404858;
    in.bands[kBandDirect]  = 0xFFC0B8A0;
    in.bands[kBandTop]     = 0xFF1040C0;   // deep blue
    in.bands[kBandMiddle]  = 0xFF3070D0;
    in.bands[kBand1]       = 0xFF5090E0;
    in.bands[kBand2]       = 0xFF70A8E8;
    in.bands[kBandSmog]    = 0xFF90C0F0;
    in.bands[kBandSun]     = 0xFFFFF0D0;
    in.bands[kBandHalo]    = 0xFFFFD8A0;
    in.fogColor = 0xFFA0C8F0;              // pale blue horizon
    in.fogEnd = 1500;
    in.outdoor = 1;
    in.skybox = 0;
    return in;
}

static void Frame(IDirect3DDevice9* dev, const SkyInputs& in)
{
    D3DSURFACE_DESC dd;
    g_ds->GetDesc(&dd);
    dev->SetRenderTarget(0, g_rt);
    dev->SetDepthStencilSurface(g_ds);
    dev->BeginScene();
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, kClear, 1.0f, 0);
    // ground: bottom-left at view z 50, bottom-right at 900
    auto win = [&](float vz) { return in.depthA + in.depthB / vz; };
    dev->SetVertexShader(NULL); dev->SetPixelShader(NULL);
    dev->SetFVF(D3DFVF_XYZRHW);
    dev->SetRenderState(D3DRS_ZENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    float zn = win(50.0f), zf = win(900.0f);
    QVtx a[4] = { { 0, H / 2.0f, zn, 1 }, { W / 2.0f, H / 2.0f, zn, 1 }, { 0, (float)H, zn, 1 }, { W / 2.0f, (float)H, zn, 1 } };
    QVtx b[4] = { { W / 2.0f, H / 2.0f, zf, 1 }, { (float)W, H / 2.0f, zf, 1 }, { W / 2.0f, (float)H, zf, 1 }, { (float)W, (float)H, zf, 1 } };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, a, sizeof(QVtx));
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, b, sizeof(QVtx));
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetRenderState(D3DRS_ZENABLE, TRUE);   // the game's state, to see it come back
    RenderSky(dev, g_ds, g_intz, dd, g_rt, in);
    dev->EndScene();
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
    const float clear[3] = { 0x20 / 255.0f, 0x20 / 255.0f, 0x20 / 255.0f };

    g_sky = 1; g_clouds = 0; g_haze = 1; g_discs = 1; g_cover = 0.45f; g_hazeMax = 0.5f; g_hazeDist = 1200;
    g_glow = 1; g_skyboxKeep = 1;
    SkyInputs in = Inputs();
    Frame(dev, in);

    float top[3], horizon[3], sunPx[3], away[3], nearG[3], farG[3];
    ReadRgb(dev, g_rt, 8, 0, top);             // looking up ~45 degrees at the left edge
    ReadRgb(dev, g_rt, 8, H / 2 - 1, horizon); // just above the horizon
    Check("sky: painted, not the clear colour", Dist(top, clear) > 0.3f, Dist(top, clear));
    Check("sky: higher up is bluer than the horizon (bands by height)",
          top[2] - top[0] > horizon[2] - horizon[0] + 0.02f, top[2] - top[0]);
    float fog[3] = { 0xA0 / 255.0f, 0xC8 / 255.0f, 0xF0 / 255.0f };
    Check("sky: the horizon row is near the game's fog colour", Dist(horizon, fog) < 0.45f, Dist(horizon, fog));
    // the sun: straight ahead (x centre), 20 degrees up: ndc.y = tan(20) * p5 = 0.73 -> row ~ 8.7
    ReadRgb(dev, g_rt, W / 2, 9, sunPx);
    ReadRgb(dev, g_rt, 4, 9, away);
    Check("sun: brighter at the sun than to the side", Lum(sunPx) > Lum(away) + 0.1f, Lum(sunPx) - Lum(away));

    ReadRgb(dev, g_rt, W / 4, H - 4, nearG);
    ReadRgb(dev, g_rt, 3 * W / 4, H - 4, farG);
    Check("haze: near ground (50 yd) barely changes", Dist(nearG, clear) < 0.08f, Dist(nearG, clear));
    Check("haze: far ground (900 yd) moves toward the sky", Dist(farG, clear) > 0.2f && farG[2] > clear[2] + 0.1f,
          Dist(farG, clear));

    // the state block put the game's state back
    DWORD z = 0, blend = 1, cw = 0;
    dev->GetRenderState(D3DRS_ZENABLE, &z);
    dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    dev->GetRenderState(D3DRS_COLORWRITEENABLE, &cw);
    IDirect3DSurface9* curDs = NULL; IDirect3DSurface9* curRt = NULL;
    dev->GetDepthStencilSurface(&curDs); dev->GetRenderTarget(0, &curRt);
    Check("state: z test, blend, colour mask, depth buffer and target back",
          z == TRUE && blend == FALSE && cw == 0xF && curDs == g_ds && curRt == g_rt, z);
    if (curDs) curDs->Release();
    if (curRt) curRt->Release();

    // the glow follows the sun: put it behind; the pixel ahead dims
    SkyInputs back = in;
    back.sun[0] = -0.94f;
    Frame(dev, back);
    float sunGone[3];
    ReadRgb(dev, g_rt, W / 2, 9, sunGone);
    Check("sun: behind the camera, the same pixel is dimmer", Lum(sunGone) < Lum(sunPx) - 0.1f,
          Lum(sunPx) - Lum(sunGone));

    // clouds: a row of sky varies with them, is smooth without
    auto rowSpread = [&](UINT y) {
        float lo = 9, hi = -9, c[3];
        for (UINT x = 0; x < W; x += 4) { ReadRgb(dev, g_rt, x, y, c); float l = Lum(c); if (l < lo) lo = l; if (l > hi) hi = l; }
        return hi - lo;
    };
    SkyInputs noSun = in;
    noSun.sun[0] = 0; noSun.sun[2] = 1;        // overhead: no glow across the row
    Frame(dev, noSun);
    float smooth = rowSpread(6);
    g_clouds = 1; g_cover = 0.5f;
    Frame(dev, noSun);
    float cloudy = rowSpread(6);
    Check("clouds: off, a sky row is smooth", smooth < 0.06f, smooth);
    Check("clouds: on, the same row varies", cloudy > smooth + 0.05f, cloudy);
    g_clouds = 0;

    // haze off: the ground stays as drawn
    g_haze = 0;
    Frame(dev, in);
    ReadRgb(dev, g_rt, 3 * W / 4, H - 4, farG);
    Check("haze off: far ground unchanged", Dist(farG, clear) < 0.01f, Dist(farG, clear));
    g_haze = 1;

    // stars: a night sky has points on it with the game's star alpha, none without
    SkyInputs night = in;
    night.sun[0] = 0.5f; night.sun[1] = 0; night.sun[2] = -0.6f;
    night.bands[kBandTop] = night.bands[kBandMiddle] = night.bands[kBand1] = 0xFF050A1C;
    night.bands[kBand2] = night.bands[kBandSmog] = night.fogColor = 0xFF101830;
    night.proj[0] = 0.25f; night.proj[5] = 0.5f;         // wide view: many cells in the frame
    auto skyMax = [&]() {
        float hi = 0;
        IDirect3DSurface9* sys = NULL;
        dev->CreateOffscreenPlainSurface(W, H, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL);
        dev->GetRenderTargetData(g_rt, sys);
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(sys->LockRect(&lr, NULL, D3DLOCK_READONLY))) {
            for (UINT y = 0; y < H / 2 - 4; ++y)
                for (UINT x = 0; x < W; ++x) {
                    const BYTE* p = (const BYTE*)lr.pBits + y * lr.Pitch + x * 4;
                    float c[3] = { p[2] / 255.0f, p[1] / 255.0f, p[0] / 255.0f };
                    if (Lum(c) > hi) hi = Lum(c);
                }
            sys->UnlockRect();
        }
        sys->Release();
        return hi;
    };
    night.stars = 0;
    Frame(dev, night);
    float noStars = skyMax();
    night.stars = 1;
    Frame(dev, night);
    float withStars = skyMax();
    Check("stars: none while the game's star alpha is 0", noStars < 0.12f, noStars);
    Check("stars: bright points at full star alpha", withStars > noStars + 0.15f, withStars);
    g_stars = 0;
    Frame(dev, night);
    Check("stars: [Sky] Stars = 0 turns them off", skyMax() < noStars + 0.01f, skyMax());
    g_stars = 1;

    // a skybox owns the sky: it keeps its colour (glow aside)
    SkyInputs sb = in;
    sb.skybox = 1;
    Frame(dev, sb);
    ReadRgb(dev, g_rt, 8, 0, top);
    Check("skybox: the sky keeps the frame's colour (glow aside)", Dist(top, clear) < 0.2f, Dist(top, clear));

    // indoors: nothing at all
    SkyInputs inside = in;
    inside.outdoor = 0;
    Frame(dev, inside);
    ReadRgb(dev, g_rt, 8, 0, top);
    ReadRgb(dev, g_rt, 3 * W / 4, H - 4, farG);
    Check("indoors: sky and ground unchanged", Dist(top, clear) < 0.01f && Dist(farG, clear) < 0.01f,
          Dist(top, clear) + Dist(farG, clear));

    // switched off: nothing
    g_sky = 0;
    Frame(dev, in);
    ReadRgb(dev, g_rt, 8, 0, top);
    Check("off: the sky stays stock", Dist(top, clear) < 0.01f, Dist(top, clear));
    g_sky = 1;

    // the bands come from the live block: a red zone sky gives a red sky
    SkyInputs red = in;
    red.bands[kBandTop] = red.bands[kBandMiddle] = red.bands[kBand1] = 0xFFC02010;
    Frame(dev, red);
    ReadRgb(dev, g_rt, 8, 0, top);
    Check("zone colours: a red sky top paints the sky red", top[0] > top[2] + 0.2f, top[0] - top[2]);

    dev->SetDepthStencilSurface(NULL);
    g_rt->Release(); g_rtTex->Release(); g_ds->Release(); g_intz->Release();
}

// A 768 x 384 picture of the pass (sky.bmp etc.) for a look by eye: ground at
// 300 yd (left) and 1400 yd (right) below the horizon, camera level.
static void Dump(IDirect3DDevice9* dev, const char* name, SkyInputs in)
{
    const UINT DW = 768, DH = 384;
    IDirect3DTexture9* intz = NULL; IDirect3DSurface9* ds = NULL;
    IDirect3DTexture9* rtTex = NULL; IDirect3DSurface9* rt = NULL;
    if (FAILED(dev->CreateTexture(DW, DH, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &intz, NULL))) return;
    intz->GetSurfaceLevel(0, &ds);
    dev->CreateTexture(DW, DH, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtTex, NULL);
    rtTex->GetSurfaceLevel(0, &rt);
    in.vp.Width = DW; in.vp.Height = DH;
    in.proj[0] = 1.0f; in.proj[5] = 2.0f;
    D3DVIEWPORT9 vp = { 0, 0, DW, DH, 0, 1 };
    dev->SetRenderTarget(0, rt);
    dev->SetDepthStencilSurface(ds);
    dev->SetViewport(&vp);
    dev->BeginScene();
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF306030, 1.0f, 0);
    auto win = [&](float vz) { return in.depthA + in.depthB / vz; };
    dev->SetVertexShader(NULL); dev->SetPixelShader(NULL);
    dev->SetFVF(D3DFVF_XYZRHW);
    dev->SetRenderState(D3DRS_ZENABLE, TRUE); dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS); dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
    float zn = win(300.0f), zf = win(1400.0f);
    QVtx a[4] = { { 0, DH / 2.0f, zn, 1 }, { DW / 2.0f, DH / 2.0f, zn, 1 }, { 0, (float)DH, zn, 1 }, { DW / 2.0f, (float)DH, zn, 1 } };
    QVtx b[4] = { { DW / 2.0f, DH / 2.0f, zf, 1 }, { (float)DW, DH / 2.0f, zf, 1 }, { DW / 2.0f, (float)DH, zf, 1 }, { (float)DW, (float)DH, zf, 1 } };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, a, sizeof(QVtx));
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, b, sizeof(QVtx));
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    D3DSURFACE_DESC dd; ds->GetDesc(&dd);
    RenderSky(dev, ds, intz, dd, rt, in);
    dev->EndScene();
    IDirect3DSurface9* sys = NULL;
    dev->CreateOffscreenPlainSurface(DW, DH, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL);
    dev->GetRenderTargetData(rt, sys);
    D3DLOCKED_RECT lr;
    if (SUCCEEDED(sys->LockRect(&lr, NULL, D3DLOCK_READONLY))) {
        FILE* f = NULL;
        if (!fopen_s(&f, name, "wb") && f) {
            BITMAPFILEHEADER fh = {}; BITMAPINFOHEADER ih = {};
            ih.biSize = sizeof(ih); ih.biWidth = DW; ih.biHeight = -(LONG)DH; ih.biPlanes = 1; ih.biBitCount = 32;
            fh.bfType = 0x4D42; fh.bfOffBits = sizeof(fh) + sizeof(ih); fh.bfSize = fh.bfOffBits + DW * DH * 4;
            fwrite(&fh, sizeof(fh), 1, f); fwrite(&ih, sizeof(ih), 1, f);
            for (UINT y = 0; y < DH; ++y) fwrite((BYTE*)lr.pBits + y * lr.Pitch, DW * 4, 1, f);
            fclose(f);
        }
        sys->UnlockRect();
    }
    sys->Release();
    dev->SetDepthStencilSurface(NULL);
    rt->Release(); rtTex->Release(); ds->Release(); intz->Release();
}

int main(int argc, char** argv)
{
    strcpy_s(g_dir, sizeof(g_dir), ".\\");
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) { printf("no Direct3D 9\n"); return 2; }
    HWND wnd = CreateWindowA("STATIC", "sky", WS_OVERLAPPEDWINDOW, 0, 0, W, H, NULL, NULL, NULL, NULL);
    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.BackBufferWidth = W; pp.BackBufferHeight = H; pp.hDeviceWindow = wnd;
    IDirect3DDevice9* dev = NULL;
    if (FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp,
                                 &dev))) {
        printf("no device\n");
        return 2;
    }
    printf("sky pass:\n");
    Tests(dev);
    if (argc > 1 && !strcmp(argv[1], "dump")) {
        g_sky = 1; g_clouds = 1; g_haze = 1; g_discs = 1; g_cover = 0.45f; g_hazeMax = 0.5f; g_hazeDist = 1200;
        SkyInputs day = Inputs();
        day.sun[0] = 0.80f; day.sun[1] = 0.45f; day.sun[2] = 0.40f;
        Dump(dev, "sky_day.bmp", day);
        SkyInputs dusk = Inputs();
        dusk.sun[0] = 0.97f; dusk.sun[1] = 0.20f; dusk.sun[2] = 0.05f;
        dusk.bands[kBandTop] = 0xFF283C78; dusk.bands[kBandMiddle] = 0xFF4A5C9C; dusk.bands[kBand1] = 0xFF8C78A0;
        dusk.bands[kBand2] = 0xFFC08878; dusk.bands[kBandSmog] = 0xFFE09860; dusk.fogColor = 0xFFD89870;
        dusk.bands[kBandSun] = 0xFFFFB070; dusk.bands[kBandHalo] = 0xFFFF9050;
        dusk.bands[kBandDirect] = 0xFFB08060; dusk.bands[kBandAmbient] = 0xFF404060;
        Dump(dev, "sky_dusk.bmp", dusk);
        SkyInputs night = Inputs();
        night.sun[0] = 0.5f; night.sun[2] = -0.6f; night.moon[0] = 0.85f; night.moon[1] = -0.35f; night.moon[2] = 0.38f;
        night.bands[kBandTop] = 0xFF050A1C; night.bands[kBandMiddle] = 0xFF0A1430; night.bands[kBand1] = 0xFF101C3C;
        night.bands[kBand2] = 0xFF18244A; night.bands[kBandSmog] = 0xFF202C50; night.fogColor = 0xFF1C2848;
        night.bands[kBandDirect] = 0xFF303850; night.bands[kBandAmbient] = 0xFF181C30;
        night.stars = 1;
        Dump(dev, "sky_night.bmp", night);
        printf("wrote sky_day.bmp, sky_dusk.bmp, sky_night.bmp\n");
    }
    printf("reset:\n");
    HRESULT hr = dev->Reset(&pp);
    Check("Reset succeeds (our state block released by the chained hook)", SUCCEEDED(hr) && !g_state, hr);
    RELEASE(g_ps); RELEASE(g_vs); RELEASE(g_decl);
    dev->Release();
    d3d->Release();
    printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
