// water_offline_test.cpp - runs water.cpp's real shaders, snapshot, per-draw
// redraw and composite on a real Direct3D 9 device (hidden window), no game.
//
// The scene: the camera 3 yd above a lake, looking along it; a sandy floor
// that rises out of the water near the camera (a beach) and falls away to
// 8 yd deep in the distance. The "client's liquid" is a blue plane at z = 0,
// alpha-blended, no depth writes, drawn through the same calls lighting.cpp's
// draw hooks make (Water_Armed / BeforeDraw / the draw / AfterDraw).
//
// Checks:
//   off      the switch off: the frame is exactly the client's
//   beach    pixels the liquid does not cover are untouched
//   water    liquid pixels change
//   shallow  just past the shore the floor shows through (no murkier than stock)
//   deep     far out the client's own colour is kept (blue stays dominant)
//   depth    the game's depth buffer is untouched (an object under the water
//            drawn afterwards is still visible)
//   state    render states, targets, viewport, shaders, FVF, texture 0 back
//   mask     Debug 1: lake pixels come out pure red (the class mask)
//   magma    a magma-class draw keeps the client's colour away from the shore
//   wading   a unit at the waterline: its rings die in the shallows
//            and where the client's shallows show the beach, nothing of ours
//   forever  WoW Forever's water (docs/FOREVER_WATER.md): the water fades in at
//            the waterline, its colour already over the shallows, grazing
//            water keeps its own colour (reflections lean to it), a foam band
//            along the shore and none in the deep
//   reset    Reset works after a frame (targets released) and the pass runs again
//
// Build + run: scripts\water_offline_test.bat
#include "../src/water.cpp"
void FrameCheck_Enter(IDirect3DDevice9*, int, bool) {}       // framecheck.inl (in lighting.cpp)
void FrameCheck_Leave(IDirect3DDevice9*, int) {}
void GfxOptions_Poll() {}                                  // gfxoptions.cpp (no client here)
void Lighting_SetWaterHooks(const WaterHooks&) {}          // lighting.cpp
#include <math.h>
#pragma comment(lib, "d3d9.lib")
#pragma comment(lib, "user32.lib")

static const UINT W = 256, H = 160;
static int g_failures = 0;
static IDirect3DDevice9* g_testDev = NULL;
static IDirect3DTexture9* g_intzTex = NULL;
static IDirect3DSurface9* g_intz = NULL;
static IDirect3DPixelShader9* g_lakePs = NULL, *g_magmaPs = NULL;
static IDirect3DVertexBuffer9* g_vb = NULL;

static void Check(const char* what, bool ok, double v)
{
    printf("  [%s] %-64s v=%.3f\n", ok ? "PASS" : "FAIL", what, v);
    if (!ok) ++g_failures;
}

// The camera: x right, y up, z forward (view); world z up, the camera at
// world (0, 0, 3) looking along world +y, pitched down 12 degrees.
static const float kNear = 0.5f, kFar = 500.0f;
static float g_pitch = 0.21f, g_camZ = 3.0f;
static float g_beach = 0.15f;                    // the floor's slope (a check may flatten the beach)     // a check may raise the camera (MakeCamera again)
static float g_proj[16], g_view[16];

static void MakeCamera()
{
    memset(g_proj, 0, sizeof(g_proj));
    float fy = 1.0f / tanf(0.5f * 1.0f), fx = fy * H / W;
    g_proj[0] = fx; g_proj[5] = fy;
    g_proj[10] = (kFar + kNear) / (kFar - kNear); g_proj[11] = 1.0f;
    g_proj[14] = -2.0f * kFar * kNear / (kFar - kNear);
    // world -> view (row vectors: v = w * M), pitched down by g_pitch about x
    float c = cosf(g_pitch), s = sinf(g_pitch);
    memset(g_view, 0, sizeof(g_view));
    g_view[0] = 1;                                   // world x -> view x
    g_view[4 + 1] = s;  g_view[4 + 2] = c;           // world y -> forward, a little up in view
    g_view[8 + 1] = c;  g_view[8 + 2] = -s;          // world z -> up, a little back
    g_view[15] = 1;
}

static void WorldToView(const float w[3], float v[3])
{
    float r[3] = { w[0], w[1], w[2] - g_camZ };         // the camera at z = 3
    for (int i = 0; i < 3; ++i) v[i] = r[0] * g_view[0 * 4 + i] + r[1] * g_view[1 * 4 + i] + r[2] * g_view[2 * 4 + i];
}

struct Vtx { float x, y, z, rhw; DWORD c; };

static Vtx Project(float wx, float wy, float wz, DWORD col)
{
    float w[3] = { wx, wy, wz }, v[3];
    WorldToView(w, v);
    float ndcx = v[0] / v[2] * g_proj[0], ndcy = v[1] / v[2] * g_proj[5];
    float ndcz = (v[2] * g_proj[10] + g_proj[14]) / v[2];
    Vtx o = { (ndcx * 0.5f + 0.5f) * W - 0.5f, (0.5f - ndcy * 0.5f) * H - 0.5f, ndcz * 0.5f + 0.5f, 1.0f / v[2], col };
    return o;
}

// the water's clock (water.cpp g_clock): frames at one time are identical, so a
// check compares like with like and nothing waits on Sleep
static DWORD g_testNow = 500000;
static DWORD WINAPI TestClock() { return g_testNow; }

static bool g_testLiquid = false, g_testFog = false, g_testNoSun = false;
// > 0: the client's liquid lets the beach show through up to this y (alpha 0),
// then fades in over 3 yd, as 3.3.5 shallows do
static float g_testShoreY = 0;
static bool TestReadFrame(Frame& f)
{
    memcpy(f.view, g_view, 64);
    memcpy(f.proj, g_proj, 64);
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i)
            f.v2w[j * 4 + i] = g_view[i * 4 + j];
    f.v2w[3] = f.v2w[7] = f.v2w[11] = 0;
    f.v2w[12] = 0; f.v2w[13] = 0; f.v2w[14] = g_camZ; f.v2w[15] = 1;
    f.farLimit = kFar * 0.98f;
    float sunW[3] = { 0.3f, 0.8f, 0.5f };            // ahead and up: a glint on the water
    float l = sqrtf(sunW[0] * sunW[0] + sunW[1] * sunW[1] + sunW[2] * sunW[2]);
    for (int j = 0; j < 3; ++j)
        f.sunV[j] = (sunW[0] * g_view[0 * 4 + j] + sunW[1] * g_view[1 * 4 + j] + sunW[2] * g_view[2 * 4 + j]) / l;
    f.sunW = g_testNoSun ? 0.0f : 1.0f;              // no sun: no glint moving with the waves
    f.sunCol[0] = 1.0f; f.sunCol[1] = 0.95f; f.sunCol[2] = 0.85f;
    f.amb[0] = 0.35f; f.amb[1] = 0.4f; f.amb[2] = 0.5f;
    f.murk[0] = 0.05f; f.murk[1] = 0.22f; f.murk[2] = 0.30f;
    // the zone's water colours (off: as when they cannot be read) and the fog
    static const float kLiq[4][3] = { { 0.2f, 0.5f, 0.6f }, { 0.05f, 0.2f, 0.4f },     // ocean
                                      { 0.45f, 0.2f, 0.3f }, { 0.35f, 0.08f, 0.22f } }; // river: purple, unlike the lake
    memcpy(f.liquid, kLiq, sizeof(kLiq));
    f.liquidOk = g_testLiquid;
    f.fogStart = g_testFog ? 2.0f : 1e9f; f.fogEnd = g_testFog ? 10.0f : 1e9f;
    return true;
}

static int g_liquidClassForTest = kClassLake;
static void TestReadLiquidShaders()
{
    memset(g_psNow, 0, sizeof(g_psNow));
    g_psNow[0] = g_lakePs;
    g_psNow[3] = g_magmaPs;
}
static IDirect3DDevice9* TestDevice() { return g_testDev; }

// ps_2_0: mov oC0, v0 (the vertex colour), assembled by hand
static const DWORD kColourPS[] = { 0xFFFF0200, 0x0200001F, 0x80000000, 0x900F0000,
                                   0x02000001, 0x800F0800, 0x90E40000, 0x0000FFFF };

// One unit for the wakes, wherever the test puts it.
static float g_unitAt[2] = { 0, 12 };
static int g_unitCount = 0;
static int TestUnits(WakeUnit* out, int cap, const float*)
{
    if (!g_unitCount || cap < 1) return 0;
    WakeUnit u = { 7, g_unitAt[0], g_unitAt[1], -1.0f, 0.0f };
    out[0] = u;
    return 1;
}

// The floor: z = 1 - 0.15 (y - 2), striped across, from y = 2 to 70.
static void DrawFloor(IDirect3DDevice9* dev)
{
    dev->SetPixelShader(NULL);
    dev->SetVertexShader(NULL);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    for (int i = 0; i < 68; ++i) {
        float y0 = 2.0f + i, y1 = y0 + 1.0f;
        DWORD col = (i & 1) ? D3DCOLOR_XRGB(150, 120, 80) : D3DCOLOR_XRGB(175, 145, 100);
        float z0 = g_beach * (2 + 1 / 0.15f - y0), z1 = g_beach * (2 + 1 / 0.15f - y1);   // the shore stays at y = 8.67
        Vtx v[4] = { Project(-60, y0, z0, col), Project(60, y0, z0, col),
                     Project(-60, y1, z1, col), Project(60, y1, z1, col) };
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(Vtx));
    }
}

// The client's liquid: a plane at z = 0, blended, no depth writes, its own
// pixel shader, from a vertex buffer (so AfterDraw can draw it again).
static void DrawLiquid(IDirect3DDevice9* dev, IDirect3DPixelShader9* ps, DWORD col)
{
    Vtx v[8] = { Project(-60, 2, 0, col), Project(60, 2, 0, col), Project(-60, 70, 0, col), Project(60, 70, 0, col) };
    UINT prims = 2;
    if (g_testShoreY > 0) {
        DWORD clear = col & 0x00FFFFFF;
        float ys[4] = { 2, g_testShoreY, g_testShoreY + 3, 70 };
        DWORD cs[4] = { clear, clear, col, col };
        for (int i = 0; i < 4; ++i) {
            v[2 * i] = Project(-60, ys[i], 0, cs[i]);
            v[2 * i + 1] = Project(60, ys[i], 0, cs[i]);
        }
        prims = 6;
    }
    void* p = NULL;
    g_vb->Lock(0, 0, &p, D3DLOCK_DISCARD);
    memcpy(p, v, sizeof(v));
    g_vb->Unlock();
    dev->SetStreamSource(0, g_vb, 0, sizeof(Vtx));
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    dev->SetPixelShader(ps);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    // as lighting.cpp's DrawPrimHook does
    if (Water_Armed() && Water_BeforeDraw(dev)) {
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, prims);
        Water_AfterDraw(dev, false, D3DPT_TRIANGLESTRIP, 0, 0, 0, 0, prims);
    } else {
        dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, prims);
    }
    dev->SetPixelShader(NULL);
    dev->SetStreamSource(0, NULL, 0, 0);
}

static bool Grab(IDirect3DDevice9* dev, DWORD* out)
{
    IDirect3DSurface9* rt = NULL, *sys = NULL;
    if (FAILED(dev->GetRenderTarget(0, &rt))) return false;
    bool ok = SUCCEEDED(dev->CreateOffscreenPlainSurface(W, H, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL)) &&
              SUCCEEDED(dev->GetRenderTargetData(rt, sys));
    if (ok) {
        D3DLOCKED_RECT lr;
        ok = SUCCEEDED(sys->LockRect(&lr, NULL, D3DLOCK_READONLY));
        if (ok) {
            for (UINT y = 0; y < H; ++y) memcpy(out + y * W, (BYTE*)lr.pBits + y * lr.Pitch, W * 4);
            sys->UnlockRect();
        }
    }
    if (sys) sys->Release();
    rt->Release();
    return ok;
}

// out\water_test\<name>.bmp, for a look at what the pass made
static void SaveBmp(const char* name, const DWORD* px)
{
    char path[MAX_PATH];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "%s.bmp", name);
    FILE* f = NULL;
    if (fopen_s(&f, path, "wb") || !f) return;
    BITMAPFILEHEADER fh = { 0x4D42, (DWORD)(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + W * H * 4), 0, 0,
                            (DWORD)(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER)) };
    BITMAPINFOHEADER ih = { sizeof(BITMAPINFOHEADER), (LONG)W, -(LONG)H, 1, 32, BI_RGB };
    fwrite(&fh, sizeof(fh), 1, f);
    fwrite(&ih, sizeof(ih), 1, f);
    fwrite(px, 4, W * H, f);
    fclose(f);
}

static float Ch(DWORD c, int i) { return ((c >> (16 - 8 * i)) & 255) / 255.0f; }
static float Dist(DWORD a, DWORD b)
{
    float d = 0;
    for (int i = 0; i < 3; ++i) d += fabsf(Ch(a, i) - Ch(b, i));
    return d / 3;
}

// The screen row where world (0, y, 0) lands.
static int RowOf(float y) { return (int)(Project(0, y, 0, 0).y + 0.5f); }

static void Frame_(IDirect3DDevice9* dev, bool water, IDirect3DPixelShader9* ps, DWORD liquidCol, bool underObj)
{
    dev->BeginScene();
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(120, 160, 210), 1.0f, 0);
    DrawFloor(dev);
    int was = g_enabled;
    g_enabled = water ? 1 : 0;
    Water_Pre();
    DrawLiquid(dev, ps, liquidCol);
    Water_Post();
    g_enabled = was;
    if (underObj) {
        // a red block under the water, 1 yd deep, in the middle distance
        dev->SetPixelShader(NULL);
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        DWORD red = D3DCOLOR_XRGB(255, 0, 0);
        Vtx v[4] = { Project(-2, 20, -1, red), Project(2, 20, -1, red), Project(-2, 24, -1, red), Project(2, 24, -1, red) };
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(Vtx));
    }
    dev->EndScene();
}

static bool MakeDepth(IDirect3DDevice9* dev)
{
    if (FAILED(dev->CreateTexture(W, H, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &g_intzTex, NULL)) ||
        FAILED(g_intzTex->GetSurfaceLevel(0, &g_intz)))
        return false;
    dev->SetDepthStencilSurface(g_intz);
    return SUCCEEDED(dev->CreateVertexBuffer(8 * sizeof(Vtx), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
                                            D3DFVF_XYZRHW | D3DFVF_DIFFUSE, D3DPOOL_DEFAULT, &g_vb, NULL));
}

int main()
{
    strcpy_s(g_dir, sizeof(g_dir), ".\\");
    _snprintf_s(g_ini, sizeof(g_ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);
    MakeCamera();
    g_readFrame = TestReadFrame;
    g_clock = TestClock;
    g_readLiquidShaders = TestReadLiquidShaders;
    g_getDevice = TestDevice;
    g_psOff = 0;                      // no CGxShader to search here
    g_active = true; g_enabled = 1; g_reflections = 1; g_debug = 0;
    g_nextPoll = g_nextIni = GetTickCount() + 3600000;     // no ini polling

    HWND wnd = CreateWindowA("STATIC", "water test", WS_POPUP, 0, 0, W, H, NULL, NULL, NULL, NULL);
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {};
    pp.BackBufferWidth = W; pp.BackBufferHeight = H; pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow = wnd; pp.Windowed = TRUE;
    pp.EnableAutoDepthStencil = FALSE;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    if (!d3d || FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING,
                                         &pp, &g_testDev))) {
        printf("no Direct3D 9 HAL device\n");
        return 2;
    }
    IDirect3DDevice9* dev = g_testDev;
    if (!MakeDepth(dev) || FAILED(dev->CreatePixelShader(kColourPS, &g_lakePs)) ||
        FAILED(dev->CreatePixelShader(kColourPS, &g_magmaPs))) {
        printf("no INTZ depth texture or ps_2_0 on this device\n");
        return 2;
    }
    static DWORD stock[W * H], out[W * H], tmp[W * H];
    const DWORD lake = D3DCOLOR_ARGB(150, 30, 80, 130);
    const DWORD magma = D3DCOLOR_ARGB(230, 230, 90, 20);
    int shoreRow = RowOf(8.67f);      // floor meets the water at y = 2 + 1 / 0.15
    int nearRow = RowOf(9.6f), farRow = RowOf(45.0f);
    printf("rows: shore %d, shallow %d, deep %d (of %u)\n", shoreRow, nearRow, farRow, H);

    printf("off / on (lake)\n");
    Frame_(dev, false, g_lakePs, lake, false);
    Grab(dev, stock);
    Frame_(dev, false, g_lakePs, lake, false);
    Grab(dev, tmp);
    double offDiff = 0;
    for (UINT i = 0; i < W * H; ++i) offDiff = fmax(offDiff, Dist(stock[i], tmp[i]));
    Check("off: the frame is the client's (max diff)", offDiff == 0, offDiff);

    // the state the pass must leave as it found it
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    Frame_(dev, true, g_lakePs, lake, false);
    Grab(dev, out);
    SaveBmp("lake_stock", stock);
    SaveBmp("lake_water", out);
    Check("the pass ran (a composite this frame)", g_saidRun, g_saidRun);
    Check("liquid draws seen as lake", g_liquidDraws[kClassLake] == 1, g_liquidDraws[kClassLake]);
    double beach = 0;
    for (int y = shoreRow + 3; y < (int)H; ++y)
        for (UINT x = 0; x < W; ++x) beach = fmax(beach, Dist(stock[y * W + x], out[y * W + x]));
    Check("beach (no liquid) untouched (max diff)", beach <= 1.0 / 255, beach);
    double changed = 0; int n = 0;
    for (int y = farRow; y < shoreRow - 2; ++y)
        for (UINT x = 0; x < W; ++x, ++n) changed += Dist(stock[y * W + x], out[y * W + x]);
    changed /= n > 0 ? n : 1;
    Check("water pixels change (mean diff >= 0.03)", changed >= 0.03, changed);
    // shallow: the floor shows through (measured with the sun down: its glint
    // drifts with the waves)
    double shS = 0, shO = 0;
    {
        static DWORD noSun[W * H];
        g_testNoSun = true;
        Frame_(dev, true, g_lakePs, lake, false);
        Grab(dev, noSun);
        g_testNoSun = false;
        Frame_(dev, false, g_lakePs, 0x00000000, false);   // the floor alone (a fully clear liquid)
        Grab(dev, tmp);
        for (UINT x = 40; x < W - 40; ++x) {
            shS += Dist(stock[nearRow * W + x], tmp[nearRow * W + x]);
            shO += Dist(noSun[nearRow * W + x], tmp[nearRow * W + x]);
        }
    }
    // Forever lays the water's colour over the shallows at half opacity (the
    // light's shallow alpha), so the floor shows through no less than in the
    // client's own water, not much more
    Check("shallow: no murkier than the client's water", shO < shS * 0.9, shO / (shS > 0 ? shS : 1));
    double blue = 0;
    for (UINT x = 40; x < W - 40; ++x) {
        DWORD c = out[farRow * W + x];
        blue += Ch(c, 2) - 0.5 * (Ch(c, 0) + Ch(c, 1));
    }
    blue /= W - 80;
    Check("deep: the client's blue stays dominant", blue > 0.05, blue);

    printf("zone water colours + fog\n");
    {
        // with the sun off: the colour's source, not how the sun lights it
        static DWORD noSunStock[W * H];
        g_testNoSun = true;
        Frame_(dev, true, g_lakePs, lake, false);
        Grab(dev, noSunStock);
        g_testLiquid = true;
        Frame_(dev, true, g_lakePs, lake, false);
        Grab(dev, tmp);
        g_testNoSun = false;
        SaveBmp("lake_zonecolour", tmp);
        // distance to the river's deep colour (0.35, 0.08, 0.22), with and without the zone's colours
        double dOwn = 0, dStock = 0, shOwn = 0;
        for (UINT x = 40; x < W - 40; ++x) {
            DWORD a = tmp[farRow * W + x], b = noSunStock[farRow * W + x];
            dOwn += fabs(Ch(a, 0) - 0.35) + fabs(Ch(a, 1) - 0.08) + fabs(Ch(a, 2) - 0.22);
            dStock += fabs(Ch(b, 0) - 0.35) + fabs(Ch(b, 1) - 0.08) + fabs(Ch(b, 2) - 0.22);
            shOwn += Dist(tmp[nearRow * W + x], noSunStock[nearRow * W + x]);
        }
        dOwn /= W - 80; dStock /= W - 80; shOwn /= W - 80;
        Check("deep: toward the zone's deep colour, not the client's frame (distance ratio)", dOwn < dStock * 0.8,
              dOwn / (dStock > 0 ? dStock : 1));
        Check("shallow: still mostly the floor (mean diff to before <= 0.15)", shOwn <= 0.15, shOwn);

        // Forever's water (docs/FOREVER_WATER.md)
        static DWORD floorOnly[W * H], dbg[W * H];
        Frame_(dev, false, g_lakePs, 0x00000000, false);
        Grab(dev, floorOnly);
        Frame_(dev, true, g_lakePs, lake, false);
        Grab(dev, tmp);
        double edgeD = 0, nearD = 0, redBlue = 0;
        for (UINT x = 40; x < W - 40; ++x) {
            edgeD += Dist(tmp[(shoreRow - 1) * W + x], floorOnly[(shoreRow - 1) * W + x]);
            nearD += Dist(tmp[nearRow * W + x], floorOnly[nearRow * W + x]);
            DWORD c = tmp[farRow * W + x];
            redBlue += Ch(c, 0) - Ch(c, 2);
        }
        edgeD /= W - 80; nearD /= W - 80; redBlue /= W - 80;
        Check("forever edge: at the waterline the floor, the water fading in (mean diff <= 0.08)", edgeD <= 0.08, edgeD);
        Check("forever shallow opacity: the zone's colour already over the shallows (mean diff >= 0.04)",
              nearD >= 0.04, nearD);
        Check("forever reflections lean to the water's colour: grazing water stays purple, not sky blue (r - b > 0)",
              redBlue > 0.0, redBlue);
        g_debug = 2;
        Frame_(dev, true, g_lakePs, lake, false);
        Grab(dev, dbg);
        g_debug = 0;
        // the band is thin from this low camera: Forever counts the depth along the
        // view, doubled looking down (2.5 (0.2 + 0.5 fr) yd of it), so it ends
        // about 0.25 yd deep; the rows just off the waterline
        double foamNear = 0, foamFar = 0;
        for (int y = shoreRow - 4; y < shoreRow; ++y) {
            double row = 0;
            for (UINT x = 40; x < W - 40; ++x) row += Ch(dbg[y * W + x], 2);
            foamNear = fmax(foamNear, row / (W - 80));
        }
        for (UINT x = 40; x < W - 40; ++x) foamFar = fmax(foamFar, Ch(dbg[farRow * W + x], 2));
        Check("forever shore band (no foam on it: Forever's data) along the shore (Debug 2 >= 0.3)", foamNear >= 0.3, foamNear);
        Check("forever shore band: none out in the deep (Debug 2 max <= 0.02)", foamFar <= 0.02, foamFar);
        // the waves die down toward the waterline (Debug 3: blue = how much of
        // the waves are left), and further out they move (the wave strength is
        // the liquid's own, as in Forever: calm, but there)
        {
            static DWORD calmV[W * H], t0[W * H], t1[W * H];
            g_debug = 3;
            Frame_(dev, true, g_lakePs, lake, false);
            Grab(dev, calmV);
            g_debug = 0;
            int outRow = RowOf(12.0f);
            double atShore = 0, outerCalm = 0;
            for (UINT x = 40; x < W - 40; ++x) {
                for (int y = shoreRow - 3; y < shoreRow; ++y) atShore += Ch(calmV[y * W + x], 2) / 3;
                outerCalm += Ch(calmV[outRow * W + x], 2);
            }
            atShore /= W - 80; outerCalm /= W - 80;
            Check("forever shallows: the waves die down at the waterline (Debug 3 calm <= 0.1)", atShore <= 0.1, atShore);
            Check("forever shallows: and are back further out (Debug 3 calm >= 0.9)", outerCalm >= 0.9, outerCalm);
            Frame_(dev, true, g_lakePs, lake, false);
            Grab(dev, t0);
            g_testNow += 1700;
            Frame_(dev, true, g_lakePs, lake, false);
            Grab(dev, t1);
            double moved = 0;
            for (UINT x = 40; x < W - 40; ++x) moved += Dist(t0[outRow * W + x], t1[outRow * W + x]);
            moved /= W - 80;
            Check("forever waves: calm but moving out in the lake (1.7 s apart, mean diff >= 0.002)", moved >= 0.002,
                  moved);
        }
        g_testFog = true;
        Frame_(dev, true, g_lakePs, lake, false);
        Grab(dev, tmp);
        double fogd = 0;
        for (UINT x = 40; x < W - 40; ++x) {
            DWORD c = tmp[farRow * W + x];
            fogd = fmax(fogd, fabs(Ch(c, 0) - 0.05) + fabs(Ch(c, 1) - 0.22) + fabs(Ch(c, 2) - 0.30));
        }
        Check("fog: water past the fog end is the fog colour (max diff)", fogd < 0.05, fogd);
        g_testLiquid = false; g_testFog = false;
    }

    printf("depth + state\n");
    DWORD rs[6]; const D3DRENDERSTATETYPE kRs[6] = { D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ALPHABLENDENABLE,
                                                     D3DRS_COLORWRITEENABLE, D3DRS_SRCBLEND, D3DRS_CULLMODE };
    int objRow = (int)(Project(0, 22, -1, 0).y + 0.5f);
    Frame_(dev, false, g_lakePs, lake, true);
    Grab(dev, out);
    int redStock = 0;
    for (UINT x = W / 2 - 4; x < W / 2 + 4; ++x) if (Ch(out[objRow * W + x], 0) > 0.9f) ++redStock;
    Frame_(dev, true, g_lakePs, lake, true);
    Grab(dev, out);
    int redSeen = 0;
    for (UINT x = W / 2 - 4; x < W / 2 + 4; ++x) if (Ch(out[objRow * W + x], 0) > 0.9f) ++redSeen;
    Check("control: the object under the water shows with water off", redStock >= 6, redStock);
    Check("the game's depth untouched (object under the water visible)", redSeen >= 6, redSeen);
    for (int i = 0; i < 6; ++i) dev->GetRenderState(kRs[i], &rs[i]);
    IDirect3DSurface9* ds = NULL, *rt = NULL, *bb = NULL;
    dev->GetDepthStencilSurface(&ds);
    dev->GetRenderTarget(0, &rt);
    dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    IDirect3DPixelShader9* ps = NULL;
    dev->GetPixelShader(&ps);
    D3DVIEWPORT9 vp;
    dev->GetViewport(&vp);
    DWORD fvf = 0;
    dev->GetFVF(&fvf);
    Check("depth surface is the game's", ds == g_intz, ds == g_intz);
    Check("render target is the back buffer", rt == bb, rt == bb);
    Check("viewport is the whole target", vp.Width == W && vp.Height == H && vp.MinZ == 0 && vp.MaxZ == 1, vp.Width);
    Check("the draw's states as the test left them (z on, no blend, all colours)",
          rs[0] == D3DZB_TRUE && rs[2] == FALSE && rs[3] == 0xF && rs[5] == D3DCULL_NONE, rs[3]);
    Check("FVF back", fvf == (D3DFVF_XYZRHW | D3DFVF_DIFFUSE), fvf);
    Check("no pixel shader left bound", ps == NULL, ps != NULL);
    if (ps) ps->Release();
    if (ds) ds->Release();
    if (rt) rt->Release();
    if (bb) bb->Release();
    // inside the draw: after Water_AfterDraw the game's own targets and blend
    {
        dev->BeginScene();
        g_enabled = 1;
        Water_Pre();
        dev->SetPixelShader(g_lakePs);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        DrawLiquid(dev, g_lakePs, lake);
        DWORD b = 0, zw = 0, cw = 0;
        dev->GetRenderState(D3DRS_SRCBLEND, &b);
        dev->GetRenderState(D3DRS_ZWRITEENABLE, &zw);
        dev->GetRenderState(D3DRS_COLORWRITEENABLE, &cw);
        IDirect3DSurface9* r2 = NULL, *d2 = NULL;
        dev->GetRenderTarget(0, &r2);
        dev->GetDepthStencilSurface(&d2);
        Check("after a liquid draw: the game's blend, depth writes, colour mask", b == D3DBLEND_SRCALPHA && zw == FALSE &&
              cw == 0xF, b);
        Check("after a liquid draw: the game's target and depth", d2 == g_intz && r2 != g_maskSurf, d2 == g_intz);
        if (r2) r2->Release();
        if (d2) d2->Release();
        Water_Post();
        dev->EndScene();
    }

    printf("mask (Debug 1)\n");
    g_debug = 1;
    Frame_(dev, true, g_lakePs, lake, false);
    Grab(dev, out);
    g_debug = 0;
    DWORD mc = out[farRow * W + W / 2];
    Check("lake pixels show the lake channel (red)", Ch(mc, 0) > 0.95f && Ch(mc, 1) < 0.05f && Ch(mc, 2) < 0.05f,
          Ch(mc, 0));

    printf("magma\n");
    Frame_(dev, false, g_magmaPs, magma, false);
    Grab(dev, stock);
    Frame_(dev, true, g_magmaPs, magma, false);
    Grab(dev, out);
    Check("liquid draws seen as magma", g_liquidDraws[kClassMagma] == 1, g_liquidDraws[kClassMagma]);
    double md = 0; n = 0;
    for (int y = farRow; y < nearRow; ++y)
        for (UINT x = 40; x < W - 40; ++x, ++n) md += Dist(stock[y * W + x], out[y * W + x]);
    md /= n > 0 ? n : 1;
    Check("magma keeps the client's colour (mean diff <= 0.06)", md <= 0.06, md);

    printf("ripples\n");
    {
        g_collectUnits = TestUnits;
        memset(g_rip, 0, sizeof(g_rip)); memset(g_track, 0, sizeof(g_track)); g_ripNext = 0;
        // the ripple list itself
        WakeUnit u = { 9, 0, 10, -1, 0 };
        UpdateWakes(&u, 1, 100000);
        u.y = 10.4f; UpdateWakes(&u, 1, 100100);
        float c[kRipples][4];
        const float cam[3] = { 0, 0, 3 };
        int made = RippleConstants(c, cam, 100100);
        Check("a new unit drops one ripple; 0.4 yd later, no other", made == 1, made);
        u.y = 11.0f; UpdateWakes(&u, 1, 100200);
        made = RippleConstants(c, cam, 100200);
        Check("after 0.8 yd it drops the next", made == 2, made);
        Check("camera-relative, at the water's height", fabsf(c[0][1] - 10.0f) < 0.01f && fabsf(c[0][2] + 3.0f) < 0.01f,
              c[0][2]);
        made = RippleConstants(c, cam, 100200 + kRippleLifeMs);
        Check("ripples die after their life", made == 0, made);

        // on screen: a still unit at (0, 12)
        memset(g_rip, 0, sizeof(g_rip)); memset(g_track, 0, sizeof(g_track)); g_ripNext = 0;
        g_wakes = 1;
        g_unitCount = 1;
        Frame_(dev, true, g_lakePs, lake, false);     // drops the first ripple
        g_testNow += 350;
        Frame_(dev, true, g_lakePs, lake, false);
        Grab(dev, out);
        g_unitCount = 0;                              // the same moment without the ripple
        memset(g_rip, 0, sizeof(g_rip));
        Frame_(dev, true, g_lakePs, lake, false);
        Grab(dev, stock);
        Vtx at = Project(0, 12, 0, 0), far_ = Project(0, 45, 0, 0);
        double dn = 0, df = 0;
        for (int dy = -5; dy <= 5; ++dy)
            for (int dx = -14; dx <= 14; ++dx) {
                dn += Dist(stock[((int)at.y + dy) * W + (int)at.x + dx], out[((int)at.y + dy) * W + (int)at.x + dx]);
                df += Dist(stock[((int)far_.y + dy / 2) * W + (int)far_.x + dx],
                           out[((int)far_.y + dy / 2) * W + (int)far_.x + dx]);
            }
        dn /= 11 * 29; df /= 11 * 29;
        Check("ripples change the water round the unit", dn > 0.012, dn);
        Check("and hardly the water far from it (the waves drift)", df < dn * 0.6, df);
        g_unitCount = 0;
        memset(g_rip, 0, sizeof(g_rip));

        // a unit wading right at the waterline (0.1 yd deep): its rings die in
        // the shallows instead of running up the beach as a pale line
        memset(g_track, 0, sizeof(g_track)); g_ripNext = 0;
        g_unitAt[1] = 9.3f;
        Vtx wade = Project(0, 9.3f, 0, 0);
        auto window = [&](const DWORD* a, const DWORD* b) {
            double d = 0; int k = 0;
            for (int y = (int)wade.y; y < shoreRow; ++y)          // from the unit up the shore
                for (int dx = -24; dx <= 24; ++dx, ++k)
                    d += Dist(a[y * W + (int)wade.x + dx], b[y * W + (int)wade.x + dx]);
            return d / (k > 0 ? k : 1);
        };
        g_unitCount = 1;
        Frame_(dev, true, g_lakePs, lake, false);     // drops the first ripple
        g_testNow += 350;
        Frame_(dev, true, g_lakePs, lake, false);
        Grab(dev, out);
        g_unitCount = 0;
        memset(g_rip, 0, sizeof(g_rip));
        Frame_(dev, true, g_lakePs, lake, false);
        Grab(dev, stock);
        double ds = window(stock, out);
        Check("wakes die at the waterline (a wading unit's rings between it and the shore, mean diff <= 0.002)",
              ds <= 0.002, ds);
        g_unitCount = 0; g_unitAt[1] = 12.0f;
        memset(g_rip, 0, sizeof(g_rip));

        // a unit running along the waterline, 0.14 yd deep, seen from above as a
        // player's camera does (the owner's pale column on the sand: a chain of
        // white churn behind it, half shown by the water fading in): no trail
        // where the water has not yet fully come in
        {
            g_pitch = 0.9f; g_camZ = 10.0f; MakeCamera();
            g_beach = 0.03f;                                      // a flat beach: a wide thin edge
            memset(g_track, 0, sizeof(g_track)); g_ripNext = 0;
            g_unitCount = 1; g_unitAt[1] = 12.0f;                 // 0.1 yd deep
            for (int i = 0; i <= 12; ++i) {
                g_unitAt[0] = -8.0f + 0.7f * i;                   // 7 yd/s
                Frame_(dev, true, g_lakePs, lake, false);
                if (i < 12) g_testNow += 100;
            }
            Grab(dev, out);
            g_unitCount = 0;
            memset(g_rip, 0, sizeof(g_rip));
            Frame_(dev, true, g_lakePs, lake, false);
            Grab(dev, stock);
            Vtx a0 = Project(-6.0f, 9.0f, 0, 0), a1 = Project(0.0f, 15.0f, 0, 0);
            double trail = 0; int k = 0;
            for (int y = (int)a1.y; y <= (int)a0.y; ++y)
                for (int x = (int)a0.x; x <= (int)a1.x; ++x, ++k) trail += Dist(stock[y * W + x], out[y * W + x]);
            trail /= k > 0 ? k : 1;
            SaveBmp("runner_on", out); SaveBmp("runner_off", stock);
            g_pitch = 0.21f; g_camZ = 3.0f; g_beach = 0.15f; MakeCamera();
            Check("a runner along the waterline leaves no pale trail in the thin edge (mean diff <= 0.004)",
                  trail <= 0.004, trail);
            g_unitCount = 0; g_unitAt[0] = 0.0f; g_unitAt[1] = 12.0f;
            memset(g_rip, 0, sizeof(g_rip));
        }

        // shallows the client draws see-through (3.3.5 shore water: the beach
        // shows to y = 11, 0.35 yd deep, and the water fades in by y = 14):
        // to the player that is beach, so no water of ours and no wake on it
        g_testShoreY = 11.0f;
        Vtx clearEnd = Project(0, 10.6f, 0, 0), deep20 = Project(0, 20, 0, 0);
        memset(g_track, 0, sizeof(g_track)); g_ripNext = 0;
        g_unitAt[1] = 10.2f;
        g_unitCount = 1;
        Frame_(dev, true, g_lakePs, lake, false);     // drops the first ripple
        g_testNow += 350;
        Frame_(dev, true, g_lakePs, lake, false);
        Grab(dev, out);
        g_unitCount = 0;
        memset(g_rip, 0, sizeof(g_rip));
        Frame_(dev, false, g_lakePs, lake, false);    // the client's own frame
        Grab(dev, stock);
        double beach = 0, deepD = 0; int nb = 0, nd = 0;
        for (int y = (int)clearEnd.y; y < shoreRow; ++y)
            for (int x = 8; x < (int)W - 8; ++x, ++nb) beach += Dist(stock[y * W + x], out[y * W + x]);
        for (int y = (int)deep20.y - 2; y <= (int)deep20.y + 2; ++y)
            for (int x = 8; x < (int)W - 8; ++x, ++nd) deepD += Dist(stock[y * W + x], out[y * W + x]);
        beach /= nb > 0 ? nb : 1; deepD /= nd > 0 ? nd : 1;
        Check("see-through shallows stay the client's beach, wake and all (mean diff <= 0.004)", beach <= 0.004, beach);
        Check("and the water past them is still ours", deepD > 0.02, deepD);
        g_testShoreY = 0;
        g_unitCount = 0; g_unitAt[1] = 12.0f;
        memset(g_rip, 0, sizeof(g_rip));
    }

    printf("under water\n");
    {
        auto under = [&](bool on, bool liquid) {
            dev->BeginScene();
            dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(120, 160, 210), 1.0f, 0);
            DrawFloor(dev);
            g_underOn = on ? 1 : 0;
            Water_PreUnder();
            if (liquid) DrawLiquid(dev, g_lakePs, lake);
            Water_Post();
            dev->EndScene();
        };
        g_underFog = 0.022f; g_caustics = 1.0f;
        under(false, true);
        Grab(dev, stock);
        under(true, true);
        Grab(dev, out);
        double d = 0;
        for (UINT i = 0; i < W * H; ++i) d += Dist(stock[i], out[i]);
        d /= W * H;
        Check("under water changes the view", d > 0.03, d);
        SaveBmp("under", out);
        under(false, false);
        Grab(dev, stock);
        under(true, false);
        Grab(dev, out);
        const float murk[3] = { 0.05f, 0.22f, 0.30f };
        auto toMurk = [&](DWORD px) {
            return (fabsf(Ch(px, 0) - murk[0]) + fabsf(Ch(px, 1) - murk[1]) + fabsf(Ch(px, 2) - murk[2])) / 3;
        };
        int nearY = H - 4, farY = RowOf(60.0f) + 1;
        float nearGain = toMurk(out[nearY * W + W / 2]) / (toMurk(stock[nearY * W + W / 2]) + 1e-4f);
        float farGain = toMurk(out[farY * W + W / 2]) / (toMurk(stock[farY * W + W / 2]) + 1e-4f);
        Check("no surface in view: still drawn, far floor hazed toward the water's colour", farGain < 0.6f, farGain);
        Check("near floor keeps most of its own colour", nearGain > farGain + 0.2f, nearGain);
        DWORD z = 0, cw = 0;
        dev->GetRenderState(D3DRS_ZENABLE, &z);
        dev->GetRenderState(D3DRS_COLORWRITEENABLE, &cw);
        IDirect3DSurface9* d2 = NULL;
        dev->GetDepthStencilSurface(&d2);
        Check("under water: depth buffer and states back", d2 == g_intz && cw == 0xF, cw);
        if (d2) d2->Release();
        under(false, false);
        Grab(dev, out);
        bool same = memcmp(stock, out, W * H * 4) == 0;
        under(false, true);
        Check("switch off: the client's frame bit for bit (no surface)", same, same);
        g_underOn = 1;
    }

    printf("reset\n");
    dev->SetDepthStencilSurface(NULL);
    RELEASE(g_intz); RELEASE(g_intzTex); RELEASE(g_vb);
    HRESULT hr = dev->Reset(&pp);
    Check("Reset succeeds after the pass (our targets released)", SUCCEEDED(hr), (double)hr);
    if (SUCCEEDED(hr) && MakeDepth(dev)) {
        g_saidRun = false;
        Frame_(dev, true, g_lakePs, lake, false);
        Check("the pass runs again after Reset", g_saidRun, g_saidRun);
    }

    printf(g_failures ? "%d FAILURE(S)\n" : "ALL PASS (0 failures)\n", g_failures);
    dev->SetDepthStencilSurface(NULL);
    ReleaseAll();
    RELEASE(g_intz); RELEASE(g_intzTex); RELEASE(g_vb); RELEASE(g_lakePs); RELEASE(g_magmaPs);
    dev->Release();
    d3d->Release();
    DestroyWindow(wnd);
    return g_failures ? 1 : 0;
}
