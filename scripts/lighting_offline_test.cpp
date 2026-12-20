// lighting_offline_test.cpp - runs lighting.cpp's real shaders, device hooks,
// recording, shadow-map replay and passes on a synthetic scene, no game needed:
// a ground plane, a 2 x 2 x 4 yd box, lit by a sun behind it so its shadow falls toward
// the camera. Run twice: the default split (the near cascade) and a 4 yd split
// (the far cascade).
//
// The scene goes through the hooked device the way the client draws: vertex
// shaders laid out like the client's (models: view space from c31..c33, the
// projection transposed in c2..c5; terrain: modelview rows c0..c3, projection
// rows c4..c7), vertex buffers, DrawPrimitive, our INTZ depth. So the shader
// classification, the recording, the projection check, the replay into both
// cascades and the lookup are all the real code.
//
// Checks, at pixels found by projecting known world points:
//   sky                                     -> AO 1, no shadow
//   open ground (near and far)              -> lit (no shadow acne either)
//   ground at the box's foot                -> AO < 1
//   ground right behind the box             -> contact shadow
//   ground in the box shadow, beyond the contact reach -> shadow map (each cascade)
//   ground beside that shadow               -> lit
//   the box face toward the camera (faces away from the sun) -> no shadow
// Then the casters from the sun's side: a box floating above the view (the
// client culls it for the camera, so it is not among the frame's draws) drawn
// only by a stand-in for the game's shadow scene, once per cascade, in that
// scene's light space (one absolute, one camera-relative with a flipped z axis):
//   its shadow on the ground in view       -> absent without the scene, there with it
//   the near box's shadow                  -> still there (from the scene's draws now)
// Bounce light: a red box tints the ground at its foot; a sunlit wall behind
// the camera, drawn only by the sun's scene, lights the ground in front of it
// (GIOffscreen: the near cascade read as a reflective shadow map).
//
// Build + run: scripts\lighting_offline_test.bat
#include "../src/lighting.cpp"

// atmosphere.cpp's particle hooks (not built here)
bool Atmosphere_BeforeDraw(IDirect3DDevice9*) { return false; }
void Atmosphere_AfterDraw(IDirect3DDevice9*) {}
bool NormalMaps_BeforeDraw(IDirect3DDevice9*) { return false; }   // normalmaps.cpp (not under test here)
void NormalMaps_AfterDraw(IDirect3DDevice9*) {}
IDirect3DTexture9* NormalMaps_GBufferInfo(UINT, UINT, float c[4]) { c[0] = c[1] = c[2] = c[3] = 0; return NULL; }
void GfxOptions_Poll() {}          // gfxoptions.cpp: the page's CVars (no client here)
#include <d3dcommon.h>     // ID3DBlob, for compiling the test's geometry shaders
#pragma comment(lib, "d3d9.lib")
#pragma comment(lib, "user32.lib")

static UINT W = 320, H = 200;       // "bench" renders larger
static int g_failures = 0;

static void Check(const char* what, bool ok, float v)
{
    printf("  [%s] %-58s v=%.3f\n", ok ? "PASS" : "FAIL", what, v);
    if (!ok) ++g_failures;
}

struct Vec { float x, y, z; };
static Vec Sub(Vec a, Vec b) { Vec r = { a.x - b.x, a.y - b.y, a.z - b.z }; return r; }
static float Dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static Vec Cross(Vec a, Vec b) { Vec r = { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; return r; }
static Vec Norm(Vec a) { float l = sqrtf(Dot(a, a)); Vec r = { a.x / l, a.y / l, a.z / l }; return r; }

static float g_view[16], g_proj[16];
static float g_testLightView[16], g_testLightProj[16];   // what the CGxDevice would hold
static float g_testV2W[16], g_testCamProj[16];   // the camera, as ReadCamNow gives it in the client
static bool TestReadCam(float* v2w, float* proj)
{
    memcpy(v2w, g_testV2W, 64);
    memcpy(proj, g_testCamProj, 64);
    return true;
}
static bool TestReadGx(float* view, float* proj)
{
    memcpy(view, g_testLightView, 64);
    memcpy(proj, g_testLightProj, 64);
    return true;
}
static Vec g_cam;

static void BuildCamera()
{
    g_cam.x = 0; g_cam.y = 0; g_cam.z = 3;
    Vec f = Norm(Vec{ 1, 0, -0.17f });
    Vec up = { 0, 0, 1 };
    Vec r = Norm(Cross(f, up));
    Vec u = Cross(r, f);
    float v[16] = { r.x, u.x, f.x, 0,  r.y, u.y, f.y, 0,  r.z, u.z, f.z, 0,
                    -Dot(g_cam, r), -Dot(g_cam, u), -Dot(g_cam, f), 1 };
    memcpy(g_view, v, sizeof(v));
    float n = 0.2f, fa = 500.0f, t = tanf(0.5f * 1.2f);
    memset(g_proj, 0, sizeof(g_proj));
    g_proj[0] = 1.0f / (t * W / H);
    g_proj[5] = 1.0f / t;
    g_proj[10] = (fa + n) / (fa - n);
    g_proj[11] = 1;
    g_proj[14] = -2 * fa * n / (fa - n);
}

static Vec ToView(Vec p)
{
    Vec r = { p.x * g_view[0] + p.y * g_view[4] + p.z * g_view[8] + g_view[12],
              p.x * g_view[1] + p.y * g_view[5] + p.z * g_view[9] + g_view[13],
              p.x * g_view[2] + p.y * g_view[6] + p.z * g_view[10] + g_view[14] };
    return r;
}

static void ToPixel(Vec p, int& px, int& py)
{
    Vec v = ToView(p);
    float nx = v.x / v.z * g_proj[0] + g_proj[8], ny = v.y / v.z * g_proj[5] + g_proj[9];
    px = (int)((nx * 0.5f + 0.5f) * W);
    py = (int)((0.5f - ny * 0.5f) * H);
}

// Like the client's model shaders (Diffuse_T1): view space from c31..c33, then
// dp4 with the projection's columns in c2..c5.
static const char kModelVsSrc[] =
    "float4 cP[4] : register(c2); float4 cMV[3] : register(c31);"
    "float4 main(float4 p : POSITION) : POSITION {"
    "  float4 r = float4(dot(cMV[0], p), dot(cMV[1], p), dot(cMV[2], p), p.w);"
    "  return float4(dot(cP[0], r), dot(cP[1], r), dot(cP[2], r), dot(cP[3], r)); }";
// Like the client's terrain shader: modelview rows c0..c3, projection rows c4..c7.
static const char kTerrainVsSrc[] =
    "row_major float4x4 cMV : register(c0); row_major float4x4 cPr : register(c4);"
    "float4 main(float4 p : POSITION) : POSITION { return mul(mul(p, cMV), cPr); }";
static const char kGeoPsSrc[] = "float4 main() : COLOR { return float4(0.5, 0.5, 0.5, 1); }";

typedef HRESULT (WINAPI* Compile_t)(LPCVOID, SIZE_T, LPCSTR, const void*, void*, LPCSTR, LPCSTR,
                                     UINT, UINT, ID3DBlob**, ID3DBlob**);

static IDirect3DSurface9* Readback(IDirect3DDevice9* dev, IDirect3DSurface9* rt, UINT w, UINT h)
{
    IDirect3DSurface9* sys = NULL;
    dev->CreateOffscreenPlainSurface(w, h, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL);
    dev->GetRenderTargetData(rt, sys);
    return sys;
}

static float Channel(IDirect3DSurface9* s, int x, int y, int shift)
{
    D3DLOCKED_RECT lr;
    s->LockRect(&lr, NULL, D3DLOCK_READONLY);
    DWORD px = ((DWORD*)((BYTE*)lr.pBits + y * lr.Pitch))[x];
    s->UnlockRect();
    return ((px >> shift) & 0xFF) / 255.0f;
}

static void SaveBmp(IDirect3DSurface9* src, UINT w, UINT h, const char* name)
{
    D3DLOCKED_RECT lr;
    src->LockRect(&lr, NULL, D3DLOCK_READONLY);
    FILE* f = NULL;
    fopen_s(&f, name, "wb");
    if (f) {
        BITMAPFILEHEADER fh = {};
        BITMAPINFOHEADER ih = {};
        ih.biSize = sizeof(ih); ih.biWidth = w; ih.biHeight = -(LONG)h; ih.biPlanes = 1;
        ih.biBitCount = 32; ih.biCompression = BI_RGB;
        fh.bfType = 0x4D42; fh.bfOffBits = sizeof(fh) + sizeof(ih);
        fh.bfSize = fh.bfOffBits + w * h * 4;
        fwrite(&fh, sizeof(fh), 1, f);
        fwrite(&ih, sizeof(ih), 1, f);
        for (UINT y = 0; y < h; ++y)
            fwrite((BYTE*)lr.pBits + y * lr.Pitch, 4, w, f);
        fclose(f);
    }
    src->UnlockRect();
}

// A crash names where it happened (offset in the exe: look it up in the .map).
static LONG WINAPI TestCrash(EXCEPTION_POINTERS* e)
{
    printf("\nCRASH 0x%08lX at %p (exe base %p)\n", e->ExceptionRecord->ExceptionCode,
           e->ExceptionRecord->ExceptionAddress, (void*)GetModuleHandleA(NULL));
    return EXCEPTION_EXECUTE_HANDLER;
}

int main(int argc, char** argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);      // a crash keeps every line printed before it
    SetUnhandledExceptionFilter(TestCrash);
    bool lowQuality = argc > 1 && !strcmp(argv[1], "low");     // ShadowQuality 1: the fixed filter, no far map
    bool bench = argc > 1 && !strcmp(argv[1], "bench");        // GPU time of the passes at 2560x1440
    if (bench) { W = 2560; H = 1440; }
    GetCurrentDirectoryA(MAX_PATH, g_dir);
    strcat_s(g_dir, "\\");
    _snprintf_s(g_ini, sizeof(g_ini), _TRUNCATE, "%sno-such.ini", g_dir);   // defaults
    ReadSettings();
    if (lowQuality) { g_smQuality = 1; g_softTaps = 0; g_farDistance = 0; }
    g_logLeft = 0;
    BuildCamera();

    // spell and fire light: particles (format 8: position, colour, uv) -> one light
    {
        struct PV { float p[3]; DWORD c; float uv[2]; };
        PV q[8];
        for (int i = 0; i < 8; ++i) {          // two green-gold quads 1 yd apart around (10, 20, 5)
            q[i].p[0] = 10.0f + ((i & 1) ? 0.5f : -0.5f) + (i >= 4 ? 1.0f : 0.0f);
            q[i].p[1] = 20.0f + ((i & 2) ? 0.5f : -0.5f);
            q[i].p[2] = 5.0f;
            q[i].c = 0xFF80FF40;              // a = 1, r 0.5, g 1, b 0.25
            q[i].uv[0] = q[i].uv[1] = 0;
        }
        float off[3] = { 100.0f, 0.0f, 0.0f };
        SpLight L = {};
        bool ok = SpLightFrom((const BYTE*)q, sizeof(PV), 12, 8, 1.0f, off, 1.0f, L);
        Check("spell light: made from glowing particles", ok, ok ? 1.0f : 0.0f);
        Check("spell light: at their centre, camera offset added",
              fabsf(L.w[0] - 110.5f) < 0.01f && fabsf(L.w[1] - 20.0f) < 0.01f && fabsf(L.w[2] - 5.0f) < 0.01f, L.w[0]);
        Check("spell light: their hue (green strongest, then red, then blue)",
              L.col[1] > L.col[0] && L.col[0] > L.col[2] && L.col[2] > 0, L.col[1]);
        Check("spell light: reaches past them, within 3..14 yd", L.r >= 3.0f && L.r <= 14.0f, L.r);
        for (int i = 0; i < 8; ++i) q[i].c = 0x00FFFFFF;     // fully transparent, SRCALPHA blend
        Check("spell light: invisible particles light nothing",
              !SpLightFrom((const BYTE*)q, sizeof(PV), 12, 8, 1.0f, off, 1.0f, L), 0.0f);

        // as the game writes them: view space, turned into the world's at the write
        {
            bool (*was)(float*, float*) = g_readCamNow;
            g_readCamNow = [](float* v2w, float* proj) -> bool {
                float rows[16] = { 1, 0, 0, 0,   0, 0, 1, 0,   0, 1, 0, 0,   100, 0, 0, 1 };
                memcpy(v2w, rows, sizeof(rows)); memset(proj, 0, 64); return true;
            };
            float pos[4][3] = { { 9, 5, 20 }, { 10, 5, 20 }, { 11, 5, 20 }, { 10, 5, 20 } };
            DWORD col[4] = { 0xFF40FF80, 0xFF40FF80, 0xFF40FF80, 0xFF40FF80 };
            g_spFillN = g_spSampN = 0;
            SpSampleFill((const BYTE*)pos, (const BYTE*)col, 12, 4, 4, 4);
            const float* w = g_spSamp[0].p;       // the first and third corner: view (10, 5, 20)
            Check("spell light: a written particle's view position becomes its world position",
                  g_spFillN == 1 && fabsf(w[0] - 110) < 0.01f && fabsf(w[1] - 20) < 0.01f && fabsf(w[2] - 5) < 0.01f, w[1]);
            g_spFillN = g_spSampN = 0;
            g_readCamNow = was;
        }

        // into a view: the world-fixed frame round a camera at the origin looking down +y
        FrameInputs fi = {};
        fi.proj[0] = fi.proj[5] = 1.0f; fi.proj[11] = 1.0f;
        float rows[16] = { 1, 0, 0, 0,   0, 0, 1, 0,   0, 1, 0, 0,   100, 0, 0, 1 };   // view x = world x, view z = world y
        memcpy(fi.viewToWorld, rows, sizeof(rows));
        fi.farLimit = 1000.0f;
        g_spSmN = 1;
        g_spSm[0].w[0] = 110.0f; g_spSm[0].w[1] = 20.0f; g_spSm[0].w[2] = 5.0f;
        g_spSm[0].col[0] = g_spSm[0].col[1] = g_spSm[0].col[2] = 1.0f; g_spSm[0].r = 6.0f;
        bool spOk = g_spOk; g_spOk = true;
        int spOn = g_spOn; g_spOn = 1;         // off by default: these checks turn it on
        PlUse use[4];
        int n = SpPrepare(fi, use, 0, 4);
        Check("spell light: placed in the view (10 right, 20 ahead, 5 up)",
              n == 1 && fabsf(use[0].v[0] - 10.0f) < 0.01f && fabsf(use[0].v[2] - 20.0f) < 0.01f &&
              fabsf(use[0].v[1] - 5.0f) < 0.01f, n ? use[0].v[2] : -1.0f);
        Check("spell light: full in its core, down to 0 at its radius (6 yd)",
              n && use[0].r == 6.0f && use[0].start > 0 && use[0].start < 1.0f, n ? use[0].start : -1.0f);
        g_spSm[0].w[1] = -20.0f;                             // behind the camera
        Check("spell light: behind the camera is left out", SpPrepare(fi, use, 0, 4) == 0, 0.0f);
        g_spSmN = 0; g_spOk = spOk; g_spOn = spOn;

        // a sparkly shoulder emitter: on one frame, off the next, its centre
        // jumping half a yard. Held over time, the light stays steady.
        {
            const float cam[3] = { 0, 0, 0 };
            g_spSmN = 0;
            float lo = 1e9f, hi = -1e9f, xlo = 1e9f, xhi = -1e9f;
            for (int f = 0; f < 240; ++f) {
                SpLight s = {};
                s.w[0] = 5.0f + ((f % 3) ? 0.5f : 0.0f); s.w[1] = 3.0f; s.w[2] = 1.5f;
                s.col[0] = 1.2f; s.col[1] = 0.6f; s.col[2] = 0.2f; s.r = 8.0f;
                SpSmooth(&s, (f & 1) ? 1 : 0, 1.0f / 60.0f, cam);
                if (f >= 120 && g_spSmN == 1) {
                    lo = g_spSm[0].col[0] < lo ? g_spSm[0].col[0] : lo;
                    hi = g_spSm[0].col[0] > hi ? g_spSm[0].col[0] : hi;
                    xlo = g_spSm[0].w[0] < xlo ? g_spSm[0].w[0] : xlo;
                    xhi = g_spSm[0].w[0] > xhi ? g_spSm[0].w[0] : xhi;
                }
            }
            Check("spell light: a flickering emitter gives one held light", g_spSmN == 1, (float)g_spSmN);
            Check("spell light: ... whose brightness barely moves (< 15%)", hi > 0 && (hi - lo) / hi < 0.15f,
                  hi > 0 ? (hi - lo) / hi : -1.0f);
            Check("spell light: ... and whose centre barely moves (< 0.3 yd)", xhi - xlo < 0.3f, xhi - xlo);
            for (int f = 0; f < 120; ++f) SpSmooth(NULL, 0, 1.0f / 60.0f, cam);
            Check("spell light: gone once its emitter stops", g_spSmN == 0, (float)g_spSmN);
            g_spSmN = 0;
        }

        // a full list (an arena of torches 230 yd off): a near torch still gets in,
        // in place of the farthest, whatever order the game draws them in
        {
            int keepCur = g_spCur;
            g_spCur = 0;
            g_spN[0] = 0;
            const float cam[3] = { 0, 0, 0 };
            for (int i = 0; i < kSpCap; ++i) {
                SpLight distant = {};
                distant.w[0] = 230.0f + 3.0f * i; distant.w[1] = 0; distant.w[2] = 0;
                distant.col[0] = 0.4f; distant.r = 9.0f;
                SpAdd(distant, cam);
            }
            SpLight nearL = {};
            nearL.w[0] = 6.0f; nearL.w[1] = 2.0f; nearL.w[2] = 1.0f; nearL.col[0] = 0.4f; nearL.r = 9.0f;
            SpAdd(nearL, cam);
            bool nearIn = false, farthestOut = true;
            for (int j = 0; j < g_spN[0]; ++j) {
                if (g_sp[0][j].w[0] == 6.0f) nearIn = true;
                if (g_sp[0][j].w[0] == 230.0f + 3.0f * (kSpCap - 1)) farthestOut = false;
            }
            Check("spell light: a full list takes a near torch in", g_spN[0] == kSpCap && nearIn, (float)g_spN[0]);
            Check("spell light: ... in place of the farthest", farthestOut, farthestOut ? 1.0f : 0.0f);
            SpLight farther = nearL;
            farther.w[0] = 900.0f;
            SpAdd(farther, cam);
            bool fartherIn = false;
            for (int j = 0; j < g_spN[0]; ++j) if (g_sp[0][j].w[0] == 900.0f) fartherIn = true;
            Check("spell light: a full list turns away one farther than all", !fartherIn, fartherIn ? 1.0f : 0.0f);
            g_spN[0] = 0;
            g_spCur = keepCur;
        }
    }

    HMODULE dc = LoadLibraryA("d3dcompiler_47.dll");
    Compile_t compile = dc ? (Compile_t)GetProcAddress(dc, "D3DCompile") : NULL;
    if (!compile) { printf("d3dcompiler_47.dll not found\n"); return 2; }

    HWND wnd = CreateWindowA("STATIC", "lighting test", WS_OVERLAPPEDWINDOW, 0, 0, W, H, NULL, NULL, NULL, NULL);
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = W;
    pp.BackBufferHeight = H;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.hDeviceWindow = wnd;
    IDirect3DDevice9* dev = NULL;
    if (FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING,
                                 &pp, &dev))) {
        printf("CreateDevice failed\n");
        return 2;
    }
    // as CreateDeviceHook does for the client's device
    RenderScale_HookDevice(dev);
    HookShadowDevice(dev);
    if (!g_smHooked) { printf("could not hook the device\n"); return 2; }

    // scene: colour target + INTZ depth, like the client's after our swap
    IDirect3DTexture9* sceneTex = NULL; IDirect3DSurface9* scene = NULL;
    dev->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sceneTex, NULL);
    sceneTex->GetSurfaceLevel(0, &scene);
    IDirect3DTexture9* depthTex = NULL; IDirect3DSurface9* depth = NULL;
    if (FAILED(dev->CreateTexture(W, H, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &depthTex, NULL))) {
        printf("no INTZ\n");
        return 2;
    }
    depthTex->GetSurfaceLevel(0, &depth);
    g_depthTex = depthTex; g_depthSurf = depth; g_ownDepth = true; g_active = true;

    IDirect3DVertexShader9* modelVs = NULL; IDirect3DVertexShader9* terrainVs = NULL;
    IDirect3DPixelShader9* geoPs = NULL;
    const char* srcs[3] = { kModelVsSrc, kTerrainVsSrc, kGeoPsSrc };
    for (int i = 0; i < 3; ++i) {
        ID3DBlob *b = NULL, *err = NULL;
        if (FAILED(compile(srcs[i], strlen(srcs[i]), "geo", NULL, NULL, "main", i < 2 ? "vs_3_0" : "ps_3_0", 0, 0,
                           &b, &err))) {
            printf("geometry shader compile failed: %s\n", err ? (const char*)err->GetBufferPointer() : "?");
            return 2;
        }
        if (i == 0) dev->CreateVertexShader((const DWORD*)b->GetBufferPointer(), &modelVs);
        if (i == 1) dev->CreateVertexShader((const DWORD*)b->GetBufferPointer(), &terrainVs);
        if (i == 2) dev->CreatePixelShader((const DWORD*)b->GetBufferPointer(), &geoPs);
    }
    VsSlot* ms = VsFind(modelVs, false);
    VsSlot* ts = VsFind(terrainVs, false);
    Check("model-style shader classified (projection in c2..c5)", ms && ms->layout == kLayoutT, ms ? (float)ms->layout : -1.0f);
    Check("terrain-style shader classified (projection in c4..c7)", ts && ts->layout == kLayoutR, ts ? (float)ts->layout : -1.0f);

    // ground (terrain shader), the near box and the far box (model shader)
    float tris[64 * 3][4];
    int n = 0;
    auto quad = [&](Vec a, Vec b, Vec c, Vec d) {
        Vec q[6] = { a, b, c, a, c, d };
        for (int i = 0; i < 6; ++i) { tris[n][0] = q[i].x; tris[n][1] = q[i].y; tris[n][2] = q[i].z; tris[n][3] = 1; ++n; }
    };
    auto box = [&](float x0, float x1, float y0, float y1, float z1, float z0 = 0) {
        quad(Vec{ x0, y0, z0 }, Vec{ x0, y1, z0 }, Vec{ x0, y1, z1 }, Vec{ x0, y0, z1 });   // front (toward camera)
        quad(Vec{ x1, y0, z0 }, Vec{ x1, y1, z0 }, Vec{ x1, y1, z1 }, Vec{ x1, y0, z1 });
        quad(Vec{ x0, y0, z0 }, Vec{ x1, y0, z0 }, Vec{ x1, y0, z1 }, Vec{ x0, y0, z1 });
        quad(Vec{ x0, y1, z0 }, Vec{ x1, y1, z0 }, Vec{ x1, y1, z1 }, Vec{ x0, y1, z1 });
        quad(Vec{ x0, y0, z1 }, Vec{ x1, y0, z1 }, Vec{ x1, y1, z1 }, Vec{ x0, y1, z1 });
        if (z0 > 0) quad(Vec{ x0, y0, z0 }, Vec{ x1, y0, z0 }, Vec{ x1, y1, z0 }, Vec{ x0, y1, z0 });
    };
    quad(Vec{ -50, -80, 0 }, Vec{ 250, -80, 0 }, Vec{ 250, 80, 0 }, Vec{ -50, 80, 0 });
    int groundVerts = n;
    box(9, 11, -1, 1, 4);
    int nearBoxVerts = n - groundVerts;
    // floating above the view (44 deg up; the view's top edge is 25 deg up): its
    // shadow falls on x 11.5..16, y 5..7, in view
    box(39, 41, 5, 7, 44, 40);
    int floatVerts = n - groundVerts - nearBoxVerts;
    // a sunlit wall behind the camera (x = -0.3, facing +x, the sun's side), drawn
    // only by the sun's shadow scene when offWall is set: the off-screen bounce
    int wallStart = n;
    quad(Vec{ -0.3f, -10, 0 }, Vec{ -0.3f, 10, 0 }, Vec{ -0.3f, 10, 10 }, Vec{ -0.3f, -10, 10 });
    IDirect3DVertexBuffer9* vb = NULL;
    dev->CreateVertexBuffer(n * 16, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &vb, NULL);
    void* mem = NULL;
    vb->Lock(0, 0, &mem, 0);
    memcpy(mem, tris, n * 16);
    vb->Unlock();

    if (!EnsureObjects(dev, W, H)) { printf("EnsureObjects failed\n"); return 2; }

    // the client's D3D projection: GL z mapped to 0..1 (z' = (z + w) / 2)
    float pd[16];
    memcpy(pd, g_proj, sizeof(pd));
    for (int r = 0; r < 4; ++r) pd[r * 4 + 2] = 0.5f * (g_proj[r * 4 + 2] + g_proj[r * 4 + 3]);
    float modelRegs[2 + 4][4] = {}, mvCols[3][4];
    for (int i = 0; i < 4; ++i)
        for (int r = 0; r < 4; ++r) modelRegs[i][r] = pd[r * 4 + i];          // c2..c5: columns
    for (int i = 0; i < 3; ++i)
        for (int r = 0; r < 4; ++r) mvCols[i][r] = g_view[r * 4 + i];        // c31..c33

    // the frame's inputs, as RunPass gathers them
    Vec sunW = Norm(Vec{ 0.5f, 0.0f, 0.8f });
    Vec sunV = Norm(Vec{ sunW.x * g_view[0] + sunW.y * g_view[4] + sunW.z * g_view[8],
                         sunW.x * g_view[1] + sunW.y * g_view[5] + sunW.z * g_view[9],
                         sunW.x * g_view[2] + sunW.y * g_view[6] + sunW.z * g_view[10] });
    FrameInputs in = {};
    D3DVIEWPORT9 vp = { 0, 0, W, H, 0, 1 };
    in.vp = vp;
    memcpy(in.proj, g_proj, sizeof(in.proj));
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i) in.viewToWorld[j * 4 + i] = g_view[i * 4 + j];
    for (int i = 0; i < 3; ++i)
        in.viewToWorld[12 + i] = -(g_view[12] * g_view[i * 4 + 0] + g_view[13] * g_view[i * 4 + 1] +
                                   g_view[14] * g_view[i * 4 + 2]);
    in.viewToWorld[15] = 1;
    in.depthA = (1.0f + g_proj[10]) * 0.5f;
    in.depthB = g_proj[14] * 0.5f;
    in.farLimit = 490.0f;
    in.sunW[0] = sunW.x; in.sunW[1] = sunW.y; in.sunW[2] = sunW.z;
    in.sunV[0] = sunV.x; in.sunV[1] = sunV.y; in.sunV[2] = sunV.z;
    in.shadowW = 0.7f; in.ambL = 0.4f; in.dirL = 0.6f;
    D3DSURFACE_DESC dd = {};
    depth->GetDesc(&dd);

    // One frame: record the scene through the hooked device (as the client
    // draws it, after Present arms the recording), then our passes.
    IDirect3DSurface9* low = NULL;
    IDirect3DSurface9* out = NULL;
    // A stand-in for the game's shadow scene (LightWindow in the client): for each
    // cascade, the box we asked for seen from 2000 yd up the light (lookAt, up =
    // x, GL ortho 1..4000), drawn through the hooked device like the client's
    // shadow shader (c2..c5 / c31..c33). Cascade 1's world is camera-relative to
    // a far-off "camera" and its view z is flipped in the shader, as a check that
    // both are worked out.
    g_lsReadGx = TestReadGx;
    g_readDrawState = NULL;               // no client memory here
    memcpy(g_testV2W, in.viewToWorld, 64);
    memcpy(g_testCamProj, in.proj, 64);
    g_readCamNow = TestReadCam;
    g_readFog = NULL;
    int giScene = 0;                         // 1 = a grey frame with a red near box, for the bounce light
    IDirect3DPixelShader9* redPs = NULL;
    {
        const char* src = "float4 main() : COLOR { return float4(1, 0.1, 0.1, 1); }";
        ID3DBlob *b = NULL, *err = NULL;
        if (SUCCEEDED(compile(src, strlen(src), "red", NULL, NULL, "main", "ps_3_0", 0, 0, &b, &err)))
            dev->CreatePixelShader((const DWORD*)b->GetBufferPointer(), &redPs);
    }
    bool offWall = false;                    // the sun's scene also draws the wall behind the camera
    int camFloat = 0;                        // the floating box among the camera's draws: 1 as terrain, 2 as a model
    IDirect3DQuery9 *tsBegin = NULL, *tsEnd = NULL, *tsFreq = NULL, *tsDisjoint = NULL;
    double passMs = 0;
    unsigned lsDraws[2] = {}, lsT = 0, lsClears = 0;
    bool lsOk[2] = {};
    // a fully transparent texture: a blended caster drawn with it casts nothing
    IDirect3DTexture9* clearTex = NULL;
    dev->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &clearTex, NULL);
    { D3DLOCKED_RECT lr; clearTex->LockRect(0, &lr, NULL, 0); *(DWORD*)lr.pBits = 0x00FFFFFF; clearTex->UnlockRect(0); }
    bool sceneStateOk = false;
    bool readBackOk = false;                 // what the game reads back during the scene is its own
    int floatMode = 0;                       // 0 solid, 1 blended + transparent texture, 2 additive,
                                             // 3 solid from a dynamic buffer the game rewrites after drawing
    // the floating box in a dynamic buffer, as the client streams most of its geometry
    IDirect3DVertexBuffer9* dynVb = NULL;
    dev->CreateVertexBuffer(floatVerts * 16, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &dynVb, NULL);
    auto fillDyn = [&](bool garbage) {
        void* dm = NULL;
        dynVb->Lock(0, 0, &dm, D3DLOCK_DISCARD);
        if (!garbage) {
            memcpy(dm, tris[groundVerts + nearBoxVerts], floatVerts * 16);
        } else {
            // what the ring holds by our pass: other vertices - here a sheet over everything
            float (*v)[4] = (float (*)[4])dm;
            for (int i = 0; i < floatVerts; ++i) {
                float k = (float)(i % 3);
                v[i][0] = k == 1 ? 3000.0f : -3000.0f; v[i][1] = k == 2 ? 3000.0f : -3000.0f;
                v[i][2] = 30.0f; v[i][3] = 1.0f;
            }
        }
        dynVb->Unlock();
    };
    auto sunSide = [&]() {
        const float fakeCam[3] = { 500.0f, -300.0f, 20.0f };
        Vec travel = { -sunW.x, -sunW.y, -sunW.z };
        for (int i = 0; i < g_prevCasCount; ++i) {
            bool rel = i == 1;
            float off[3] = { rel ? fakeCam[0] : 0.0f, rel ? fakeCam[1] : 0.0f, rel ? fakeCam[2] : 0.0f };
            float s[3] = { 1, 1, rel ? -1.0f : 1.0f };
            float e = g_prevRad[i] * 1.5f + 3.0f;
            Vec ctr = { g_prevCenter[i][0] - off[0], g_prevCenter[i][1] - off[1], g_prevCenter[i][2] - off[2] };
            Vec eye = { ctr.x - travel.x * 2000, ctr.y - travel.y * 2000, ctr.z - travel.z * 2000 };
            Vec zA = Norm(Sub(eye, ctr)), xA = Norm(Cross(Vec{ 1, 0, 0 }, zA)), yA = Cross(zA, xA);
            float V[16] = { xA.x, yA.x, zA.x, 0,  xA.y, yA.y, zA.y, 0,  xA.z, yA.z, zA.z, 0,
                            -Dot(xA, eye), -Dot(yA, eye), -Dot(zA, eye), 1 };
            float nn = 1, ff = 4000;
            float P[16] = { 1 / e, 0, 0, 0,  0, 1 / e, 0, 0,  0, 0, -2 / (ff - nn), 0,  0, 0, -(ff + nn) / (ff - nn), 1 };
            memcpy(g_testLightView, V, 64);
            memcpy(g_testLightProj, P, 64);
            float pdL[16];
            memcpy(pdL, P, 64);
            for (int r = 0; r < 4; ++r) pdL[r * 4 + 2] = 0.5f * (P[r * 4 + 2] + P[r * 4 + 3]);
            // modelview = translate(-off) . V . D, projection = D . pd (D = the axis signs)
            float MV[16];
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c) {
                    float v = V[r * 4 + c];
                    if (r == 3) v += -off[0] * V[c] - off[1] * V[4 + c] - off[2] * V[8 + c];
                    MV[r * 4 + c] = v * (c < 3 ? s[c] : 1.0f);
                }
            float regsL[4][4], mvL[3][4];
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r) regsL[c][r] = pdL[r * 4 + c] * (r < 3 ? s[r] : 1.0f);
            for (int c = 0; c < 3; ++c)
                for (int r = 0; r < 4; ++r) mvL[c][r] = MV[r * 4 + c];
            float ctrW[3] = { g_prevCenter[i][0], g_prevCenter[i][1], g_prevCenter[i][2] };
            LightSpaceBegin(i, ctrW, e, fakeCam);
            dev->SetVertexShader(modelVs);
            dev->SetVertexShaderConstantF(2, &regsL[0][0], 4);
            dev->SetVertexShaderConstantF(31, &mvL[0][0], 3);
            ShClearStub(3, -1);                  // the scene's clear: swallowed (never reaches the gx)
            dev->DrawPrimitive(D3DPT_TRIANGLELIST, groundVerts, nearBoxVerts / 3);
            if (floatMode == 1 || floatMode == 2) {
                dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
                dev->SetRenderState(D3DRS_SRCBLEND, floatMode == 2 ? D3DBLEND_ONE : D3DBLEND_SRCALPHA);
                dev->SetRenderState(D3DRS_DESTBLEND, floatMode == 2 ? D3DBLEND_ONE : D3DBLEND_INVSRCALPHA);
                dev->SetTexture(0, clearTex);
            }
            if (floatMode == 3) {
                fillDyn(false);
                dev->SetStreamSource(0, dynVb, 0, 16);
                dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0, floatVerts / 3);
                dev->SetStreamSource(0, vb, 0, 16);
            } else {
                dev->DrawPrimitive(D3DPT_TRIANGLELIST, groundVerts + nearBoxVerts, floatVerts / 3);
            }
            if (floatMode == 1 || floatMode == 2) {
                dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
                dev->SetTexture(0, NULL);
            }
            if (offWall)
                dev->DrawPrimitive(D3DPT_TRIANGLELIST, wallStart, 2);
            IDirect3DSurface9 *savedDs = NULL, *savedRt = NULL;
            if (i == g_prevCasCount - 1) {
                // the game sets state while its scene draws: held, then applied at the end
                dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_CW);
                dev->SetPixelShader(geoPs);
                // and reads the device back, as gx saves its depth (0x68E510) to put back later
                dev->GetDepthStencilSurface(&savedDs);
                dev->GetRenderTarget(0, &savedRt);
            }
            LightSpaceEnd();
            if (savedDs || savedRt) {
                readBackOk = savedDs == depth && savedRt == scene;
                dev->SetDepthStencilSurface(savedDs);          // gx's restore (0x68E540)
                if (savedDs) savedDs->Release();
                if (savedRt) savedRt->Release();
            }
        }
        g_lsDone = true;
        IDirect3DSurface9 *rt0 = NULL, *ds0 = NULL;
        IDirect3DPixelShader9* ps0 = NULL;
        DWORD cull = 0;
        dev->GetRenderTarget(0, &rt0);
        dev->GetDepthStencilSurface(&ds0);
        dev->GetPixelShader(&ps0);
        dev->GetRenderState(D3DRS_CULLMODE, &cull);
        sceneStateOk = rt0 == scene && ds0 == depth && ps0 == geoPs && cull == D3DCULL_CW && readBackOk;
        if (rt0) rt0->Release();
        if (ds0) ds0->Release();
        if (ps0) ps0->Release();
    };

    auto frame = [&](float split, int debug, bool withScene = false) -> bool {
        if (low) { low->Release(); low = NULL; }
        if (out) { out->Release(); out = NULL; }
        g_smSplit = split;
        g_debug = debug;
        dev->BeginScene();
        dev->SetRenderTarget(0, scene);
        dev->SetDepthStencilSurface(depth);
        ArmCapture(dev);
        dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFFFFFFFF, 1.0f, 0);
        if (withScene) sunSide();
        if (withScene && floatMode == 3) fillDyn(true);   // rewritten before our pass
        dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
        dev->SetVertexDeclaration(g_decl);
        dev->SetStreamSource(0, vb, 0, 16);
        dev->SetPixelShader(geoPs);
        // terrain: c0..c3 modelview rows, c4..c7 projection rows
        dev->SetVertexShader(terrainVs);
        dev->SetVertexShaderConstantF(0, g_view, 4);
        dev->SetVertexShaderConstantF(4, pd, 4);
        dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0, groundVerts / 3);
        if (camFloat == 1)
            dev->DrawPrimitive(D3DPT_TRIANGLELIST, groundVerts + nearBoxVerts, floatVerts / 3);
        // models: c2..c5 projection columns, c31..c33 modelview columns
        dev->SetVertexShader(modelVs);
        dev->SetVertexShaderConstantF(2, &modelRegs[0][0], 4);
        dev->SetVertexShaderConstantF(31, &mvCols[0][0], 3);
        dev->DrawPrimitive(D3DPT_TRIANGLELIST, groundVerts, nearBoxVerts / 3);
        if (camFloat == 2)
            dev->DrawPrimitive(D3DPT_TRIANGLELIST, groundVerts + nearBoxVerts, floatVerts / 3);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        unsigned recorded = g_capDraws;
        lsDraws[0] = g_ls[0].draws; lsDraws[1] = g_ls[1].draws;
        lsOk[0] = g_ls[0].ok; lsOk[1] = g_ls[1].ok;
        lsT = g_capByLayout[kLayoutT];
        lsClears = g_lsClears;
        g_logLeft = 1;
        if (giScene) {                       // paint the frame: grey, the near box red (depth as drawn)
            g_capturing = false;
            dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFF808080, 1.0f, 0);
            dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
            dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
            dev->SetPixelShader(redPs);
            dev->DrawPrimitive(D3DPT_TRIANGLELIST, groundVerts, nearBoxVerts / 3);
            dev->SetPixelShader(geoPs);
        }
        if (tsBegin) { tsDisjoint->Issue(D3DISSUE_BEGIN); tsFreq->Issue(D3DISSUE_END); tsBegin->Issue(D3DISSUE_END); }
        bool ok = RenderLighting(dev, depth, depthTex, dd, scene, in);
        if (tsBegin) { tsEnd->Issue(D3DISSUE_END); tsDisjoint->Issue(D3DISSUE_END); }
        dev->EndScene();
        low = Readback(dev, g_lowSurf, g_lowW, g_lowH);
        out = Readback(dev, scene, W, H);
        if (tsBegin) {
            UINT64 b = 0, e = 0, f = 0; BOOL dj = TRUE;
            while (tsBegin->GetData(&b, 8, D3DGETDATA_FLUSH) == S_FALSE) {}
            while (tsEnd->GetData(&e, 8, D3DGETDATA_FLUSH) == S_FALSE) {}
            while (tsFreq->GetData(&f, 8, D3DGETDATA_FLUSH) == S_FALSE) {}
            while (tsDisjoint->GetData(&dj, sizeof(dj), D3DGETDATA_FLUSH) == S_FALSE) {}
            passMs = (!dj && f) ? (double)(e - b) * 1000.0 / (double)f : -1;
        }
        return ok && (camFloat || recorded == (withScene ? 1u + lsDraws[0] + lsDraws[1] : 2u));
    };

    float scale = 0;
    auto at = [&](const char* what, Vec p, float& ao, float& contact, float& comp) {
        int px, py;
        ToPixel(p, px, py);
        int lx = (int)(px * scale), ly = (int)(py * scale);
        ao = Channel(low, lx, ly, 16);
        contact = Channel(low, lx, ly, 8);
        comp = Channel(out, px, py, 16);
        printf("  %-34s pixel %3d,%3d  ao %.3f  contact %.3f  composite %.3f\n", what, px, py, ao, contact, comp);
    };

    if (bench) {
        dev->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &tsBegin);
        dev->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &tsEnd);
        dev->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &tsFreq);
        dev->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &tsDisjoint);
        if (!tsBegin || !tsEnd || !tsFreq || !tsDisjoint) { printf("no timestamp queries\n"); return 2; }
        D3DADAPTER_IDENTIFIER9 id = {};
        d3d->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, &id);
        printf("GPU time of the lighting passes, %ux%u, %s (tiny scene: fill cost only, not the casters' draws)\n",
               W, H, id.Description);
        static char ini[MAX_PATH];
        _snprintf_s(ini, sizeof(ini), _TRUNCATE, "%sbench.ini", g_dir);
        const char* names[3] = { "Low (the shadows as before)", "High", "Ultra" };
        for (int round = 0; round < 3; ++round)          // the first warms the GPU's clocks up
        for (int q = 1; q <= 3; ++q) {
            char v[4];
            _snprintf_s(v, sizeof(v), _TRUNCATE, "%d", q);
            WritePrivateProfileStringA("Lighting", "ShadowQuality", v, ini);
            strcpy_s(g_ini, sizeof(g_ini), ini);
            ReadSettings();
            g_logLeft = 0;
            double sum = 0;
            int count = 0;
            for (int i = 0; i < 220; ++i) {
                frame(g_smSplit, 0, true);
                if (i >= 20 && passMs > 0) { sum += passMs; ++count; }
            }
            if (round) {
                double without = 0;
                int n2 = 0;
                g_giOn = 0;
                for (int i = 0; i < 220; ++i) {
                    frame(g_smSplit, 0, true);
                    if (i >= 20 && passMs > 0) { without += passMs; ++n2; }
                }
                g_giOn = 1;
                double noOff = 0;
                int n3 = 0;
                g_giOffscreen = 0;
                for (int i = 0; i < 220; ++i) {
                    frame(g_smSplit, 0, true);
                    if (i >= 20 && passMs > 0) { noOff += passMs; ++n3; }
                }
                g_giOffscreen = 1;
                printf("    of which bounce light %.3f ms (off-screen part %.3f ms)\n",
                       (count ? sum / count : 0) - (n2 ? without / n2 : 0),
                       (count ? sum / count : 0) - (n3 ? noOff / n3 : 0));
            }
            if (round)
                printf("  quality %d %-28s %.3f ms  (atlas %ux%u %s, far map %u, %u draws)\n", q, names[q - 1],
                       count ? sum / count : -1.0, g_smW, g_smH, g_lastLive ? "live" : "replayed", g_farW, g_farDraws);
        }
        DeleteFileA(ini);
        return 0;
    }

    Check("frame 1: two draws recorded, passes ran", frame(25.0f, 0), (float)g_lastReplayDraws);
    scale = (float)g_lowW / W;
    Check("both draws replayed into both cascades", g_lastReplayDraws == 4, (float)g_lastReplayDraws);
    Check("both projections accepted", !g_layoutBad[kLayoutT] && !g_layoutBad[kLayoutR],
          (float)((g_layoutBad[kLayoutT] ? 1 : 0) + (g_layoutBad[kLayoutR] ? 2 : 0)));
    printf("Lighting offline test (%ux%u, pass 1 at %ux%u; shadow map %ux%u, %d cascades, split %.0f)\n", W, H,
           g_lowW, g_lowH, g_smW, g_smH, g_smCascades, g_smSplit);
    float ao, ct, comp;
    at("sky", Vec{ 400, 0, 120 }, ao, ct, comp);
    Check("sky: no occlusion, no shadow", ao > 0.99f && ct > 0.99f && comp > 0.99f, comp);
    at("open ground, near", Vec{ 6, 4, 0 }, ao, ct, comp);
    Check("open ground, near: lit (no acne)", comp > 0.95f, comp);
    at("open ground, far", Vec{ 45, -12, 0 }, ao, ct, comp);
    Check("open ground, far: lit (no acne)", comp > 0.95f, comp);
    {
        int px, py;
        ToPixel(Vec{ 8.75f, 0.5f, 0 }, px, py);
        float darkest = 1;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                darkest = min(darkest, Channel(low, (int)(px * scale) + dx, (int)(py * scale) + dy, 16));
        Check("box foot: occluded (darkest of 3x3 texels)", darkest < 0.9f, darkest);
    }
    at("ground right behind the box", Vec{ 8.9f, 0.2f, 0 }, ao, ct, comp);
    Check("right behind the box: contact shadow", ct < 0.8f, ct);
    at("box shadow, past contact reach", Vec{ 7.4f, 0.2f, 0 }, ao, ct, comp);
    Check("box shadow: shadow map, near cascade", comp < 0.8f, comp);
    Check("box shadow: not from the contact march", ct > 0.95f, ct);
    at("beside the box shadow", Vec{ 7.4f, 2.5f, 0 }, ao, ct, comp);
    Check("beside the box shadow: lit", comp > 0.95f, comp);
    at("box face toward the camera", Vec{ 9, 0.3f, 3 }, ao, ct, comp);
    Check("box front faces away from the sun: no shadow", ct > 0.99f && comp > 0.9f, comp);
    at("under the floating box (camera only)", Vec{ 14, 6, 0 }, ao, ct, comp);
    Check("floating box, camera's draws only: no shadow (the old gap)", comp > 0.95f, comp);
    SaveBmp(out, W, H, "composite.bmp");
    SaveBmp(low, g_lowW, g_lowH, "terms.bmp");

    // the far cascade: split at 4 yd puts the box and its shadow in it
    Check("frame 2 (split 4 yd): passes ran", frame(4.0f, 0), (float)g_lastReplayDraws);
    at("box shadow, far cascade", Vec{ 7.4f, 0.2f, 0 }, ao, ct, comp);
    Check("box shadow: shadow map, far cascade", comp < 0.8f, comp);
    at("beside the box shadow, far cascade", Vec{ 7.4f, 2.5f, 0 }, ao, ct, comp);
    Check("beside the box shadow, far cascade: lit", comp > 0.95f, comp);
    at("open ground, far cascade", Vec{ 6, 4, 0 }, ao, ct, comp);
    Check("open ground, far cascade: lit (no acne)", comp > 0.95f, comp);
    SaveBmp(out, W, H, "composite_far.bmp");

    // casters from the sun's side, near cascade then far
    for (int pass = 0; pass < 2; ++pass) {
        float split = pass ? 4.0f : 25.0f;
        const char* cn = pass ? "far" : "near";
        char what[96];
        bool ran = frame(split, 0, true);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "sun side, %s: passes ran", cn);
        Check(what, ran, (float)g_lastReplayDraws);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "sun side, %s: 2 + 2 scene draws recorded", cn);
        Check(what, lsDraws[0] == 2 && lsDraws[1] == 2, (float)(lsDraws[0] * 10 + lsDraws[1]));
        _snprintf_s(what, sizeof(what), _TRUNCATE, "sun side, %s: both light spaces understood", cn);
        Check(what, lsOk[0] && lsOk[1], (float)((lsOk[0] ? 1 : 0) + (lsOk[1] ? 2 : 0)));
        _snprintf_s(what, sizeof(what), _TRUNCATE, "sun side, %s: camera's model draws left out", cn);
        Check(what, lsT == 0, (float)lsT);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "sun side, %s: the scene's clears swallowed", cn);
        Check(what, lsClears == 2, (float)lsClears);
        at("under the floating box", Vec{ 14, 6, 0 }, ao, ct, comp);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "sun side, %s: floating box casts", cn);
        Check(what, comp < 0.8f, comp);
        at("near box shadow", Vec{ 7.4f, 0.2f, 0 }, ao, ct, comp);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "sun side, %s: near box shadow still there", cn);
        Check(what, comp < 0.8f, comp);
        at("beside the near box shadow", Vec{ 7.4f, 2.5f, 0 }, ao, ct, comp);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "sun side, %s: beside it lit", cn);
        Check(what, comp > 0.95f, comp);
        at("open ground", Vec{ 6, 4, 0 }, ao, ct, comp);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "sun side, %s: open ground lit (no acne)", cn);
        Check(what, comp > 0.95f, comp);
        at("open ground, far", Vec{ 45, -12, 0 }, ao, ct, comp);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "sun side, %s: far open ground lit", cn);
        Check(what, comp > 0.95f, comp);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "sun side, %s: the game's target, depth, shader and states back", cn);
        Check(what, sceneStateOk, sceneStateOk ? 1.0f : 0.0f);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "sun side, %s: drawn as the game drew (no replay)", cn);
        Check(what, g_lastLive && g_lastLiveTerrain == 1, (float)g_lastLiveTerrain);
        if (!pass) SaveBmp(out, W, H, "composite_sunside.bmp");
    }

    // a dynamic buffer the game rewrites between its shadow draw and our pass
    // (the blinking: a later replay read the new contents)
    floatMode = 3;
    frame(25.0f, 0, true);
    at("under the floating box", Vec{ 14, 6, 0 }, ao, ct, comp);
    Check("dynamic buffer rewritten after the draw: drawn as the game drew", g_lastLive, g_lastLive ? 1.0f : 0.0f);
    Check("dynamic buffer rewritten after the draw: floating box still casts", comp < 0.8f, comp);
    at("open ground", Vec{ 6, 4, 0 }, ao, ct, comp);
    Check("dynamic buffer rewritten after the draw: open ground lit", comp > 0.95f, comp);
    at("beside the near box shadow", Vec{ 7.4f, 2.5f, 0 }, ao, ct, comp);
    Check("dynamic buffer rewritten after the draw: beside the shadow lit", comp > 0.95f, comp);
    floatMode = 0;

    // soft layers: blended casters cut by their texture's alpha, additive ones dropped
    for (floatMode = 1; floatMode <= 2; ++floatMode) {
        const char* mn = floatMode == 1 ? "blended, transparent texture" : "additive";
        char what[96];
        frame(25.0f, 0, true);
        at("under the floating box", Vec{ 14, 6, 0 }, ao, ct, comp);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "floating box %s: casts nothing", mn);
        Check(what, comp > 0.95f, comp);
        at("near box shadow", Vec{ 7.4f, 0.2f, 0 }, ao, ct, comp);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "floating box %s: near box still casts", mn);
        Check(what, comp < 0.8f, comp);
    }
    floatMode = 0;

    // the soft filter: a high caster's penumbra is wider than the fixed filter's
    {
        auto partial = [&](int taps) -> int {
            int keep = g_softTaps;
            g_softTaps = taps;
            frame(25.0f, 4, true);
            g_softTaps = keep;
            int count = 0, cx, cy;
            ToPixel(Vec{ 14, 6, 0 }, cx, cy);
            for (int y = cy - 14; y <= cy + 14; ++y)
                for (int x = cx - 40; x <= cx + 40; ++x) {
                    if (x < 0 || y < 0 || x >= (int)W || y >= (int)H) continue;
                    float v = Channel(out, x, y, 16);
                    if (v > 0.08f && v < 0.92f) ++count;
                }
            return count;
        };
        int hard = partial(0), soft = partial(14);
        Check("soft shadows: more penumbra under a 40 yd caster", soft > hard * 3 / 2, (float)(soft * 1000 + hard));
    }

    // bounce light: a red box on grey ground tints the ground at its foot, and
    // nothing changes where nothing stands around
    {
        int keep = g_giOn;
        float nearOff[3], nearOn[3], farOff[3], farOn[3];
        for (int gi = 0; gi < 2; ++gi) {
            g_giOn = gi;
            giScene = 1;
            frame(25.0f, 0, true);
            giScene = 0;
            int px, py;
            for (int k = 0; k < 3; ++k) {
                ToPixel(Vec{ 8.4f, 0.0f, 0 }, px, py);
                (gi ? nearOn : nearOff)[k] = Channel(out, px, py, 16 - 8 * k);
                ToPixel(Vec{ 6, 4, 0 }, px, py);
                (gi ? farOn : farOff)[k] = Channel(out, px, py, 16 - 8 * k);
            }
            if (gi) SaveBmp(out, W, H, "composite_gi.bmp");
        }
        g_giOn = keep;
        printf("  bounce: at the box's foot off %.3f %.3f %.3f on %.3f %.3f %.3f; open off %.3f %.3f %.3f on %.3f %.3f %.3f\n",
               nearOff[0], nearOff[1], nearOff[2], nearOn[0], nearOn[1], nearOn[2], farOff[0], farOff[1], farOff[2],
               farOn[0], farOn[1], farOn[2]);
        Check("bounce light: the ground by the red box turns redder", nearOn[0] - nearOff[0] > 0.03f,
              nearOn[0] - nearOff[0]);
        Check("bounce light: red carries, green barely", nearOn[0] - nearOff[0] > 3 * (nearOn[1] - nearOff[1]),
              nearOn[1] - nearOff[1]);
        Check("bounce light: open ground unchanged", fabsf(farOn[0] - farOff[0]) < 0.02f &&
              fabsf(farOn[1] - farOff[1]) < 0.02f, farOn[0] - farOff[0]);
        // a sample brighter than GIClamp allows (the red box at 0.1) is held to it:
        // a glowing pixel lights its surroundings far less
        float keepClamp = g_giClamp, capped[3];
        g_giOn = 1;
        g_giClamp = 0.1f;
        giScene = 1;
        frame(25.0f, 0, true);
        giScene = 0;
        {
            int px, py;
            ToPixel(Vec{ 8.4f, 0.0f, 0 }, px, py);
            for (int k = 0; k < 3; ++k) capped[k] = Channel(out, px, py, 16 - 8 * k);
        }
        g_giClamp = keepClamp;
        g_giOn = keep;
        printf("  bounce: GIClamp 0.1 at the box's foot %.3f %.3f %.3f%s", capped[0], capped[1], capped[2], "\n");
        Check("bounce light: a sample over GIClamp is held to it",
              capped[0] - nearOff[0] < 0.35f * (nearOn[0] - nearOff[0]), capped[0] - nearOff[0]);

        // off-screen bounce (GIOffscreen): a tall sunlit wall behind the camera,
        // drawn only by the sun's shadow scene (the camera never sees it). The
        // ground in view in front of it brightens with GIOffscreen on and not
        // without; ground beyond its reach stays as it was. GIRadius 10: the
        // first ground in view is 3.5 yd from the wall.
        int keepOff = g_giOffscreen;
        float keepRadius = g_giRadius;
        float sideOff[3], sideOn[3], openOff[3], openOn[3], rawOn = 0, rawOff = 0;
        g_giOn = 1;
        g_giRadius = 10.0f;
        offWall = true;
        for (int dbg = 0; dbg < 2; ++dbg)
        for (int o = 0; o < 2; ++o) {
            g_giOffscreen = o;
            g_giDebug = dbg;
            giScene = 1;
            frame(25.0f, 0, true);
            giScene = 0;
            int px, py;
            ToPixel(Vec{ 3.6f, 1.5f, 0 }, px, py);
            if (dbg) {
                (o ? rawOn : rawOff) = Channel(out, px, py, 8);     // the gathered light alone (green)
                continue;
            }
            for (int k = 0; k < 3; ++k) {
                ToPixel(Vec{ 3.6f, 1.5f, 0 }, px, py);
                (o ? sideOn : sideOff)[k] = Channel(out, px, py, 16 - 8 * k);
                ToPixel(Vec{ 45, -12, 0 }, px, py);
                (o ? openOn : openOff)[k] = Channel(out, px, py, 16 - 8 * k);
            }
            if (o) SaveBmp(out, W, H, "composite_gi_offscreen.bmp");
        }
        offWall = false;
        g_giOffscreen = keepOff;
        g_giRadius = keepRadius;
        g_giDebug = 0;
        g_giOn = keep;
        printf("  off-screen bounce: in front of the wall behind the camera off %.3f %.3f %.3f on %.3f %.3f %.3f "
               "(gathered %.3f -> %.3f); far ground off %.3f on %.3f\n", sideOff[0], sideOff[1], sideOff[2], sideOn[0],
               sideOn[1], sideOn[2], rawOff, rawOn, openOff[1], openOn[1]);
        float gain = sideOn[1] - sideOff[1];
        Check("off-screen bounce: a sunlit wall behind the camera lights the ground", gain > 0.005f, gain);
        Check("off-screen bounce: gathered light from it", rawOn - rawOff > 0.006f, rawOn - rawOff);
        Check("off-screen bounce: not blown out", gain < 0.25f, gain);
        Check("off-screen bounce: ground out of its reach unchanged", fabsf(openOn[1] - openOff[1]) < 0.01f,
              openOn[1] - openOff[1]);
    }

    // the far map: cascades end at 12 yd, the floating box's shadow is at 14
    if (!lowQuality) {
        float keepDist = g_smDistance, keepFar = g_farDistance;
        int keepModels = g_farModels;
        g_smDistance = 12.0f;
        g_farDistance = 200.0f;
        for (int live = 0; live < 2; ++live) {
            const char* how = live ? "drawn as the game draws" : "cascades replayed";
            char what[96];
            camFloat = 1;
            g_farModels = 0;
            frame(4.0f, 0, live != 0);
            frame(4.0f, 0, live != 0);
            at("far: under the floating box", Vec{ 14, 6, 0 }, ao, ct, comp);
            _snprintf_s(what, sizeof(what), _TRUNCATE, "far map, %s: terrain casts past the cascades", how);
            Check(what, comp < 0.8f, comp);
            at("far: open ground", Vec{ 16, -4, 0 }, ao, ct, comp);
            _snprintf_s(what, sizeof(what), _TRUNCATE, "far map, %s: open ground lit (no acne)", how);
            Check(what, comp > 0.95f, comp);
            g_farDistance = 0;
            frame(4.0f, 0, live != 0);
            at("far off: under the floating box", Vec{ 14, 6, 0 }, ao, ct, comp);
            _snprintf_s(what, sizeof(what), _TRUNCATE, "far map off, %s: nothing past the cascades", how);
            Check(what, comp > 0.95f, comp);
            g_farDistance = 200.0f;
            camFloat = 2;
            frame(4.0f, 0, live != 0);
            at("far: model caster, terrain only", Vec{ 14, 6, 0 }, ao, ct, comp);
            _snprintf_s(what, sizeof(what), _TRUNCATE, "far map, %s, High: a model casts nothing", how);
            Check(what, comp > 0.95f, comp);
            g_farModels = 1;
            frame(4.0f, 0, live != 0);
            at("far: model caster, models on", Vec{ 14, 6, 0 }, ao, ct, comp);
            _snprintf_s(what, sizeof(what), _TRUNCATE, "far map, %s, Ultra: the model casts", how);
            Check(what, comp < 0.8f, comp);
            if (live) {
                _snprintf_s(what, sizeof(what), _TRUNCATE, "far map, %s: the game's target, depth, states back", how);
                Check(what, sceneStateOk, sceneStateOk ? 1.0f : 0.0f);
            }
        }
        camFloat = 0;
        g_smDistance = keepDist;
        g_farDistance = keepFar;
        g_farModels = keepModels;
    }

    // for a look by eye: the AO term and the shadow-map visibility alone
    frame(25.0f, 1);
    SaveBmp(out, W, H, "debug_ao.bmp");
    frame(25.0f, 4);
    SaveBmp(out, W, H, "debug_map.bmp");
    if (getenv("LIGHTING_TEST_ROWS"))
        for (int y = 70; y < 90; ++y) {
            float dir = (100.0f - y - 0.5f) / 100.0f / g_proj[5];   // ndc y / p5 = view y / z
            printf("    row %d: map %.3f (view slope %.4f)\n", y, Channel(out, 60, y, 16), dir);
        }

    // composite*.bmp: the multiplier over the whole frame; terms.bmp: pass 1
    // (R = AO, G = contact visibility, B = N.L, A = hit)
    low->Release(); out->Release();
    // render scale: its hooks sit under lighting's, so the depth tracker keeps
    // the client's own surface through a redirect and a pass restoring ours
    {
        printf("render scale under the depth tracker\n");
        IDirect3DSurface9* bb = NULL, *cur = NULL, *scaled = NULL;
        dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
        dev->SetRenderTarget(0, bb);
        dev->SetDepthStencilSurface(depth);
        RenderScale_SetScale(0.5f);
        Check("redirected over lighting's hooks", RenderScale_Begin(dev), 1.0f);
        Check("tracker still on the world depth after the swap", g_curDepth == g_depthSurf, 0.0f);
        dev->GetDepthStencilSurface(&scaled);
        Check("a pass reads the scaled depth", scaled != depth, 0.0f);
        dev->SetDepthStencilSurface(NULL);
        dev->SetDepthStencilSurface(scaled);            // as a pass puts back what it read
        Check("restoring it counts as the world depth", g_curDepth == g_depthSurf, 0.0f);
        dev->SetRenderTarget(0, bb);
        dev->SetDepthStencilSurface(depth);             // as the client after a texture target
        dev->GetDepthStencilSurface(&cur);
        Check("the client's depth binds the scaled one", cur == scaled, 0.0f);
        cur->Release();
        scaled->Release();
        RenderScale_End(false);
        dev->GetDepthStencilSurface(&cur);
        Check("real depth back after the redirect", cur == depth && g_curDepth == g_depthSurf, 0.0f);
        cur->Release();
        bb->Release();
        RenderScale_SetScale(1.0f);
        RenderScale_Begin(dev);                         // gives the targets back
    }

    // framecheck: a dark screen is caught at Present (occlusion count over a
    // small copy, no stall), it lighting up again too, and a pass leaving a
    // state the interface needs changed is reported
    {
        printf("framecheck\n");
        IDirect3DSurface9* bb = NULL;
        dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
        auto show = [&](D3DCOLOR c, int frames) {
            for (int i = 0; i < frames; ++i) {
                dev->SetRenderTarget(0, bb);
                dev->Clear(0, NULL, D3DCLEAR_TARGET, c, 1.0f, 0);
                dev->Present(NULL, NULL, NULL, NULL);          // through PresentHook
                Sleep(1);
            }
        };
        show(D3DCOLOR_XRGB(90, 120, 150), 40);
        Check("framecheck ran at Present", g_fcSaidRun && g_fcOn, g_fcSaidRun ? 1.0f : 0.0f);
        Check("a lit screen is not dark", !g_fcDark, (float)g_fcEvents);
        show(D3DCOLOR_XRGB(2, 8, 13), 40);                      // the owner's dark frame
        Check("a black screen is caught", g_fcDark, (float)g_fcEvents);
        show(D3DCOLOR_XRGB(90, 120, 150), 40);
        Check("lit again", !g_fcDark, (float)g_fcEvents);
        // the check itself left the game's target and viewport as they were
        IDirect3DSurface9* cur = NULL;
        dev->GetRenderTarget(0, &cur);
        dev->Clear(0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(90, 120, 150), 1.0f, 0);
        FrameCheck_Present(dev);
        IDirect3DSurface9* after = NULL;
        dev->GetRenderTarget(0, &after);
        D3DVIEWPORT9 vp = {};
        dev->GetViewport(&vp);
        Check("the check puts the target back", after == cur && vp.Width == W && vp.Height == H, (float)vp.Width);
        if (cur) cur->Release();
        if (after) after->Release();

        DWORD before = g_fcLeakCount[kFcSky];
        FrameCheck_Enter(dev, kFcSky);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
        FrameCheck_Leave(dev, kFcSky);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        Check("a pass leaving colour writes off is reported", g_fcLeakCount[kFcSky] == before + 1,
              (float)(g_fcLeakCount[kFcSky] - before));
        FrameCheck_Enter(dev, kFcSky);
        dev->SetRenderTarget(0, scene);
        FrameCheck_Leave(dev, kFcSky);
        dev->SetRenderTarget(0, bb);
        Check("a pass leaving another target bound is reported", g_fcLeakCount[kFcSky] == before + 2,
              (float)(g_fcLeakCount[kFcSky] - before));
        FrameCheck_Enter(dev, kFcSky);
        FrameCheck_Leave(dev, kFcSky);
        Check("a clean pass is not", g_fcLeakCount[kFcSky] == before + 2, (float)(g_fcLeakCount[kFcSky] - before));

        // the 12-20 black screen: inside the game's shadow scene (hold on) a
        // draw that saves the device's states, sets its own and puts the saved
        // ones back (outline.inl's mask did) hands the shadow map's states to
        // the game. Lighting_InShadowScene says when to stay out; the frame
        // check reports the leak when someone does not.
        Check("not in the shadow scene outside it", !Lighting_InShadowScene(), 0.0f);
        dev->SetRenderTarget(0, bb);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        DWORD sceneBefore = g_fcLeakCount[kFcScene];
        FrameCheck_Enter(dev, kFcScene);
        bool began = EnsureShadowMap(dev, (UINT)(g_smSize * g_smCascades), (UINT)g_smSize) && OwnBegin(dev, true);
        Check("in the shadow scene while its hold is on", began && Lighting_InShadowScene(), began ? 1.0f : 0.0f);
        DWORD savedCw = 0;
        dev->GetRenderState(D3DRS_COLORWRITEENABLE, &savedCw);   // the shadow map's 0
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_GREEN);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, savedCw);
        OwnEnd();
        FrameCheck_Leave(dev, kFcScene);
        DWORD cw = 0;
        dev->GetRenderState(D3DRS_COLORWRITEENABLE, &cw);
        Check("(the old outline way leaves colour writes off)", began && cw == 0, (float)cw);
        Check("the frame check reports it", g_fcLeakCount[kFcScene] == sceneBefore + 1,
              (float)(g_fcLeakCount[kFcScene] - sceneBefore));
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        Check("out of the shadow scene after it", !Lighting_InShadowScene(), 0.0f);
        bb->Release();
    }

    {
        printf("\nthe runtime rewrites the constant setter on Reset (12-20 see-through):\n");
        void** vt = *(void***)dev;
        DWORD old = 0;
        VirtualProtect(&vt[kVtSetVSConstF], sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
        vt[kVtSetVSConstF] = (void*)g_realSetConstF;              // as d3d9's Reset leaves it
        VirtualProtect(&vt[kVtSetVSConstF], sizeof(void*), old, &old);
        bool cap = g_capturing, inPass = g_inPass;
        g_capturing = true; g_inPass = false;
        float before[4][4], up[4][4] = { { 0.5f, 0, 0, 0 }, { 0, 0.25f, 0, 0 }, { 0, 0, 0.125f, -0.1f }, { 0, 0, 0, 1 } };
        memcpy(before, g_capRunF[2], sizeof(before));
        dev->SetVertexShaderConstantF(2, &up[0][0], 4);
        Check("(with the hook gone the tracker misses the upload)", memcmp(g_capRunF[2], up, sizeof(up)) != 0, 0.0f);
        Check("the first draw's check takes the device's projection", SyncTrackedConsts(dev, 2, 4) &&
              memcmp(g_capRunF[2], up, sizeof(up)) == 0, g_capRunF[2][0]);
        Check("and the setter is hooked again", vt[kVtSetVSConstF] == (void*)&SetConstFHook, 0.0f);
        up[0][0] = 0.75f;
        dev->SetVertexShaderConstantF(2, &up[0][0], 4);
        Check("uploads are tracked again", g_capRunF[2][0] == 0.75f, g_capRunF[2][0]);
        // a slot another of our modules hooked over ours is left alone
        void* chained = (void*)&SetConstIHook;
        VirtualProtect(&vt[kVtSetVSConstF], sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
        vt[kVtSetVSConstF] = (void*)g_realSetConstF;
        VirtualProtect(&vt[kVtSetVSConstF], sizeof(void*), old, &old);
        RecheckDeviceHooks(dev, "test Reset");
        Check("a Reset's check hooks it again", vt[kVtSetVSConstF] == (void*)&SetConstFHook, 0.0f);
        void* realI = (void*)g_realSetConstI;
        VirtualProtect(&vt[kVtSetVSConstB], sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
        void* savedB = vt[kVtSetVSConstB];
        vt[kVtSetVSConstB] = chained;                              // stands in for another module's hook
        VirtualProtect(&vt[kVtSetVSConstB], sizeof(void*), old, &old);
        RecheckDeviceHooks(dev, "test chain");
        Check("a chained hook of ours is not replaced", vt[kVtSetVSConstB] == chained && g_realSetConstI == realI, 0.0f);
        VirtualProtect(&vt[kVtSetVSConstB], sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
        vt[kVtSetVSConstB] = savedB;
        VirtualProtect(&vt[kVtSetVSConstB], sizeof(void*), old, &old);
        dev->SetVertexShaderConstantF(2, &before[0][0], 4);
        g_capturing = cap; g_inPass = inPass;
    }

    printf("\n%s (%d failure%s)\n", g_failures ? "FAILED" : "ALL PASS", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
