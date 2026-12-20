// pointlights_offline_test.cpp - runs lighting.cpp's point lights with no game:
// the real scene-light collect (the engine's light grid, a model's M2 light
// block, map lights through the AddLight hook), the conversion into our view
// space, the per-tile pass and PS_PointLights, on a synthetic ground plane.
//
// The engine's structures are built in memory the way the 3.3.5 client lays
// them out (docs/POINT_LIGHTS_RE.md, "Scene lights"): a CM2Scene with its
// 64 x 64 light grid and active model list, a CM2Model whose runtime light
// array holds the CM2Light linked in the grid, and the M2 header's light block
// with attenuation start / end tracks.
//
// Checks:
//   scene: the light is listed with no draw at all, in the right place, with
//          its block's start/end; stale / foreign / directional / hidden
//          lights are left out; a light missing a frame is held, then dropped
//   map lights: AddLight hands them over once (not stack temporaries, not
//          other scenes'), with a range from the engine's coefficients
//   pass: ground under the light turns redder (green, blue barely move); ground
//         beyond the radius, and the sky, are untouched; strength 0 = untouched
//   draw order: whatever drew before the pass (with whatever lights), and
//         however the grid is linked, the frame is identical
//   falloff: smoothstep(start, end) x N.L, flat inside the start
//   tiles: 32 lights a tile at most, tiles with the same lights share draws
//
// Build + run: scripts\pointlights_offline_test.bat
#include "../src/lighting.cpp"

// atmosphere.cpp's particle hooks (not built here)
bool Atmosphere_BeforeDraw(IDirect3DDevice9*) { return false; }
void Atmosphere_AfterDraw(IDirect3DDevice9*) {}
bool NormalMaps_BeforeDraw(IDirect3DDevice9*) { return false; }   // normalmaps.cpp (not under test here)
void NormalMaps_AfterDraw(IDirect3DDevice9*) {}
IDirect3DTexture9* NormalMaps_GBufferInfo(UINT, UINT, float c[4]) { c[0] = c[1] = c[2] = c[3] = 0; return NULL; }
void GfxOptions_Poll() {}          // gfxoptions.cpp: the page's CVars (no client here)
#include <d3dcommon.h>
#pragma comment(lib, "d3d9.lib")
#pragma comment(lib, "user32.lib")

static const UINT W = 320, H = 200;
static int g_failures = 0;

static void Check(const char* what, bool ok, float v)
{
    printf("  [%s] %-62s %.4f\n", ok ? "PASS" : "FAIL", what, v);
    if (!ok) ++g_failures;
}

struct Vec { float x, y, z; };
static Vec Sub(Vec a, Vec b) { Vec r = { a.x - b.x, a.y - b.y, a.z - b.z }; return r; }
static float Dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static Vec Cross(Vec a, Vec b) { Vec r = { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; return r; }
static Vec Norm(Vec a) { float l = sqrtf(Dot(a, a)); Vec r = { a.x / l, a.y / l, a.z / l }; return r; }

static float g_view[16], g_proj[16];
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

// Like the client's Diffuse_T1 with lights: view space from c31..c33, the
// projection's columns in c2..c5, 4 point lights in c17..c27.
static const char kLitVsSrc[] =
    "float4 cP[4] : register(c2); float4 cLc[4] : register(c17); float4 cLp[4] : register(c21);"
    "float4 cLa[3] : register(c25); float4 cMV[3] : register(c31);"
    "struct O { float4 pos : POSITION; float4 col : COLOR0; };"
    "O main(float4 p : POSITION) { O o;"
    "  float4 r = float4(dot(cMV[0], p), dot(cMV[1], p), dot(cMV[2], p), p.w);"
    "  o.pos = float4(dot(cP[0], r), dot(cP[1], r), dot(cP[2], r), dot(cP[3], r));"
    "  float3 acc = 0;"
    "  [unroll] for (int i = 0; i < 4; ++i) { float d = length(cLp[i].xyz - r.xyz);"
    "    acc += cLc[i].rgb / (cLa[0][i] + cLa[1][i] * d + cLa[2][i] * d * d); }"
    "  o.col = float4(acc * 1e-4, 1); return o; }";
static const char kPlainVsSrc[] =
    "float4 cP[4] : register(c2); float4 cMV[3] : register(c31);"
    "float4 main(float4 p : POSITION) : POSITION {"
    "  float4 r = float4(dot(cMV[0], p), dot(cMV[1], p), dot(cMV[2], p), p.w);"
    "  return float4(dot(cP[0], r), dot(cP[1], r), dot(cP[2], r), dot(cP[3], r)); }";
static const char kGeoPsSrc[] = "float4 main() : COLOR { return float4(0.5, 0.5, 0.5, 1); }";

typedef HRESULT (WINAPI* Compile_t)(LPCVOID, SIZE_T, LPCSTR, const void*, void*, LPCSTR, LPCSTR,
                                     UINT, UINT, ID3DBlob**, ID3DBlob**);

static void Pixel(IDirect3DDevice9* dev, IDirect3DSurface9* rt, int x, int y, float out[3])
{
    IDirect3DSurface9* sys = NULL;
    dev->CreateOffscreenPlainSurface(W, H, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL);
    dev->GetRenderTargetData(rt, sys);
    D3DLOCKED_RECT lr;
    sys->LockRect(&lr, NULL, D3DLOCK_READONLY);
    DWORD px = ((DWORD*)((BYTE*)lr.pBits + y * lr.Pitch))[x];
    sys->UnlockRect();
    sys->Release();
    out[0] = ((px >> 16) & 0xFF) / 255.0f;
    out[1] = ((px >> 8) & 0xFF) / 255.0f;
    out[2] = (px & 0xFF) / 255.0f;
}

// the engine's scene, built by main()
static BYTE* g_scene = NULL;
static BYTE* TestScene() { return g_scene; }
static int g_testAdds = 0;
static void __fastcall TestAddLightFast(void*, void*, void*) { ++g_testAdds; }
#define TestAddLight ((AddLight_t)(void*)TestAddLightFast)

// A CM2Light as the engine leaves it: in the world scene, updated this frame
// (stamp 100), a point light, visible, the constructor's 0 + 0.7 d + 0.03 d^2.
static void MakeLight(BYTE* L, Vec p, float r, float g, float b)
{
    memset(L, 0, 0x6C);
    *(BYTE**)(L + kL_Scene) = g_scene;
    *(DWORD*)(L + kL_Stamp) = 100;
    *(DWORD*)(L + kL_Type) = 1;
    float* pos = (float*)(L + kL_Pos); pos[0] = p.x; pos[1] = p.y; pos[2] = p.z;
    float* col = (float*)(L + kL_Diffuse); col[0] = r; col[1] = g; col[2] = b;
    float* att = (float*)(L + kL_Att); att[0] = 0; att[1] = 0.7f; att[2] = 0.03f;
    *(DWORD*)(L + kL_Visible) = 1;
}

static void Link(BYTE** grid, BYTE* L, int cell)
{
    *(BYTE**)(L + kL_Next) = grid[cell];
    grid[cell] = L;
}

// The ground point (z 0) a pixel's centre shows.
static Vec PixelToGround(int px, int py)
{
    float nx = (px + 0.5f) / W * 2 - 1, ny = 1 - (py + 0.5f) / H * 2;
    float v[3] = { (nx - g_proj[8]) / g_proj[0], (ny - g_proj[9]) / g_proj[5], 1 };
    Vec d = { 0, 0, 0 };
    d.x = v[0] * g_view[0] + v[1] * g_view[1] + v[2] * g_view[2];
    d.y = v[0] * g_view[4] + v[1] * g_view[5] + v[2] * g_view[6];
    d.z = v[0] * g_view[8] + v[1] * g_view[9] + v[2] * g_view[10];
    float t = -g_cam.z / d.z;
    Vec r = { g_cam.x + t * d.x, g_cam.y + t * d.y, 0 };
    return r;
}

int main()
{
    GetCurrentDirectoryA(MAX_PATH, g_dir);
    strcat_s(g_dir, "\\");
    _snprintf_s(g_ini, sizeof(g_ini), _TRUNCATE, "%sno-such.ini", g_dir);   // defaults
    ReadSettings();
    g_logLeft = 0;
    BuildCamera();

    HMODULE dc = LoadLibraryA("d3dcompiler_47.dll");
    Compile_t compile = dc ? (Compile_t)GetProcAddress(dc, "D3DCompile") : NULL;
    if (!compile) { printf("d3dcompiler_47.dll not found\n"); return 2; }

    HWND wnd = CreateWindowA("STATIC", "point lights test", WS_OVERLAPPEDWINDOW, 0, 0, W, H, NULL, NULL, NULL, NULL);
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
    HookShadowDevice(dev);
    if (!g_smHooked) { printf("could not hook the device\n"); return 2; }

    IDirect3DTexture9* sceneTex = NULL; IDirect3DSurface9* scene = NULL;
    dev->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sceneTex, NULL);
    sceneTex->GetSurfaceLevel(0, &scene);
    IDirect3DTexture9* depthTex = NULL; IDirect3DSurface9* depth = NULL;
    if (FAILED(dev->CreateTexture(W, H, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &depthTex, NULL))) {
        printf("no INTZ\n");
        return 2;
    }
    depthTex->GetSurfaceLevel(0, &depth);

    IDirect3DVertexShader9* litVs = NULL; IDirect3DVertexShader9* plainVs = NULL;
    IDirect3DPixelShader9* geoPs = NULL;
    const char* srcs[3] = { kLitVsSrc, kPlainVsSrc, kGeoPsSrc };
    for (int i = 0; i < 3; ++i) {
        ID3DBlob *b = NULL, *err = NULL;
        if (FAILED(compile(srcs[i], strlen(srcs[i]), "geo", NULL, NULL, "main", i < 2 ? "vs_3_0" : "ps_3_0", 0, 0,
                           &b, &err))) {
            printf("geometry shader compile failed: %s\n", err ? (const char*)err->GetBufferPointer() : "?");
            return 2;
        }
        if (i == 0) dev->CreateVertexShader((const DWORD*)b->GetBufferPointer(), &litVs);
        if (i == 1) dev->CreateVertexShader((const DWORD*)b->GetBufferPointer(), &plainVs);
        if (i == 2) dev->CreatePixelShader((const DWORD*)b->GetBufferPointer(), &geoPs);
    }
    // ground: 300 x 160 yd at z 0
    float tris[6][4];
    Vec q[6] = { { -50, -80, 0 }, { 250, -80, 0 }, { 250, 80, 0 }, { -50, -80, 0 }, { 250, 80, 0 }, { -50, 80, 0 } };
    for (int i = 0; i < 6; ++i) { tris[i][0] = q[i].x; tris[i][1] = q[i].y; tris[i][2] = q[i].z; tris[i][3] = 1; }
    IDirect3DVertexBuffer9* vb = NULL;
    dev->CreateVertexBuffer(sizeof(tris), D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &vb, NULL);
    void* mem = NULL;
    vb->Lock(0, 0, &mem, 0);
    memcpy(mem, tris, sizeof(tris));
    vb->Unlock();
    IDirect3DVertexDeclaration9* decl = NULL;
    D3DVERTEXELEMENT9 el[] = { { 0, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_POSITION, 0 }, D3DDECL_END() };
    dev->CreateVertexDeclaration(el, &decl);

    // the client's D3D projection: GL z mapped to 0..1
    float pd[16];
    memcpy(pd, g_proj, sizeof(pd));
    for (int r = 0; r < 4; ++r) pd[r * 4 + 2] = 0.5f * (g_proj[r * 4 + 2] + g_proj[r * 4 + 3]);
    float projCols[4][4], mvCols[3][4];
    for (int i = 0; i < 4; ++i)
        for (int r = 0; r < 4; ++r) projCols[i][r] = pd[r * 4 + i];
    for (int i = 0; i < 3; ++i)
        for (int r = 0; r < 4; ++r) mvCols[i][r] = g_view[r * 4 + i];

    // the frame's inputs, as RunPass gathers them
    FrameInputs in = {};
    D3DVIEWPORT9 vp = { 0, 0, W, H, 0, 1 };
    in.vp = vp;
    memcpy(in.proj, g_proj, sizeof(in.proj));
    in.depthA = (1.0f + g_proj[10]) * 0.5f;
    in.depthB = g_proj[14] * 0.5f;
    in.farLimit = 490.0f;
    in.ambL = 0.4f; in.dirL = 0.6f;
    for (int k = 0; k < 3; ++k)
        for (int j = 0; j < 3; ++j) in.viewToWorld[k * 4 + j] = g_view[j * 4 + k];
    in.viewToWorld[12] = g_cam.x; in.viewToWorld[13] = g_cam.y; in.viewToWorld[14] = g_cam.z;
    in.viewToWorld[15] = 1;

    // ---- the engine's scene, as lighting.cpp reads it
    printf("scene\n");
    g_scene = (BYTE*)calloc(1, 0x100);
    BYTE** grid = (BYTE**)calloc(4096, sizeof(BYTE*));
    *(BYTE***)(g_scene + kS_Grid) = grid;
    *(DWORD*)(g_scene + kS_Stamp) = 100;
    g_plSceneFn = TestScene;
    g_plSceneOk = true;
    // a model with one M2 light block: attenuation start 2, end 6
    BYTE* model = (BYTE*)calloc(1, 0x300);
    BYTE* rd = (BYTE*)calloc(1, 0x200);
    BYTE* hdr = (BYTE*)calloc(1, 0x200);
    BYTE* file = (BYTE*)calloc(1, kFileStride);
    BYTE* rt = (BYTE*)calloc(1, kRtStride);
    static float attStart = 2.0f, attEnd = 6.0f;
    static DWORD seqStart[2] = { 1, 0 }, seqEnd[2] = { 1, 0 };
    seqStart[1] = (DWORD)&attStart; seqEnd[1] = (DWORD)&attEnd;
    *(DWORD*)(file + kFileAttStart + 0x0C) = 1; *(DWORD**)(file + kFileAttStart + 0x10) = seqStart;
    *(DWORD*)(file + kFileAttEnd + 0x0C) = 1;   *(DWORD**)(file + kFileAttEnd + 0x10) = seqEnd;
    *(DWORD*)(hdr + kH_LightCount) = 1; *(BYTE**)(hdr + kH_Lights) = file;
    *(DWORD*)(rd + kRd_Flags) = 3; *(BYTE**)(rd + kRd_Header) = hdr;
    *(BYTE**)(model + kM_Shared) = rd; *(BYTE**)(model + kM_Lights) = rt;
    *(DWORD*)(rt + kRtHas) = 1;
    *(BYTE**)(g_scene + kS_Active) = model;
    // its light: red, 1 yd over the ground 10 yd ahead
    Vec lightW = { 10, 0, 1 };
    Vec lightV = ToView(lightW);
    BYTE* L = rt + kRtLight;
    MakeLight(L, lightW, 1, 0, 0);
    Link(grid, L, 0);

    auto collect = [&]() { ++g_frameNo; PlCollect(); };
    collect();
    Check("the model's light is in the list (no draw needed)", g_plCount == 1 && g_plGrid == 1, (float)g_plCount);
    PlUse use[kPlUseCap];
    int n = PlPrepare(in, use, kPlUseCap);
    float err = n ? fabsf(use[0].v[0] - lightV.x) + fabsf(use[0].v[1] - lightV.y) + fabsf(use[0].v[2] - lightV.z) : 99;
    Check("it lands where it is (world -> view)", n == 1 && err < 1e-3f, err);
    Check("start / end from its M2 light block (2, 6 yd)", n == 1 && use[0].start == 2.0f && use[0].r == 6.0f,
          n ? use[0].start * 10 + use[0].r : 0);

    // lights the engine's own pick leaves out are left out too
    BYTE* stale = (BYTE*)calloc(1, 0x80); MakeLight(stale, Vec{ 12, 2, 1 }, 1, 0, 0);
    *(DWORD*)(stale + kL_Stamp) = 99; Link(grid, stale, 7);
    BYTE* other = (BYTE*)calloc(1, 0x80); MakeLight(other, Vec{ 12, -2, 1 }, 1, 0, 0);
    *(BYTE**)(other + kL_Scene) = (BYTE*)0x1234; Link(grid, other, 7);
    BYTE* sun = (BYTE*)calloc(1, 0x80); MakeLight(sun, Vec{ 12, 0, 3 }, 1, 1, 1);
    *(DWORD*)(sun + kL_Type) = 0; Link(grid, sun, 9);
    BYTE* off = (BYTE*)calloc(1, 0x80); MakeLight(off, Vec{ 14, 0, 1 }, 0, 1, 0);
    *(DWORD*)(off + kL_Visible) = 0; Link(grid, off, 9);
    collect();
    Check("a stale, foreign, directional or hidden light is not taken", g_plCount == 1, (float)g_plCount);
    grid[7] = grid[9] = NULL;

    // a model not animated for a frame or two: its light is held, then dropped
    *(DWORD*)(g_scene + kS_Stamp) = 101;          // the light still says 100
    int held = 0;
    for (int f = 0; f < kPlHold; ++f) { collect(); held += g_plCount; }
    Check("a light missing from a frame is held (no blink)", held == kPlHold, (float)held);
    collect();
    Check("... and dropped once it stays gone", g_plCount == 0, (float)g_plCount);
    *(DWORD*)(g_scene + kS_Stamp) = 100;
    collect();

    // map lights: handed to a world object's lighting through AddLight
    printf("map lights\n");
    g_plAddReal = TestAddLight;
    g_plHookOk = true;
    BYTE lighting[0x100] = {};
    *(BYTE**)lighting = g_scene;
    BYTE* mapLight = (BYTE*)calloc(1, 0x80);
    MakeLight(mapLight, Vec{ 30, 6, 2 }, 0, 1, 0);
    *(BYTE**)(mapLight + kL_Scene) = NULL;
    BYTE stackLight[0x80] = {};
    MakeLight(stackLight, Vec{ 30, -6, 2 }, 0, 1, 0);
    *(BYTE**)(stackLight + kL_Scene) = NULL;
    BYTE portrait[0x100] = {};
    *(BYTE**)portrait = (BYTE*)0x5678;
    g_testAdds = 0;
    AddLightHook(lighting, NULL, mapLight);
    AddLightHook(lighting, NULL, mapLight);       // a second object near it
    AddLightHook(lighting, NULL, stackLight);     // a temporary on the stack
    AddLightHook(portrait, NULL, mapLight);       // another scene's lighting
    Check("AddLight still runs the engine's own", g_testAdds == 4, (float)g_testAdds);
    Check("a map light handed out once is kept once", g_plLooseN == 1, (float)g_plLooseN);
    collect();
    const PlLight* ml = NULL;
    for (int i = 0; i < g_plCount; ++i) if (g_pl[i].id == mapLight) ml = &g_pl[i];
    Check("the map light joins the scene's list", g_plCount == 2 && ml && g_plMap == 1, (float)g_plCount);
    Check("its range from the engine's 0 + 0.7 d + 0.03 d^2 (1.36 .. 10 yd)",
          ml && fabsf(ml->start - 1.36f) < 0.02f && fabsf(ml->end - 10.0f) < 0.05f, ml ? ml->end : 0);
    int keep = g_plCount;
    for (int f = 0; f <= kPlHold; ++f) collect();
    Check("a map light no object asks for again goes after the hold", g_plCount == keep - 1, (float)g_plCount);

    // the pass, the way RenderLighting runs it after the composite
    printf("pass\n");
    if (!EnsureObjects(dev, W, H)) { printf("EnsureObjects failed\n"); return 2; }
    const float base[4][4] = {
        { (float)W, (float)H, 1.0f / W, 1.0f / H },
        { 0, 0, (float)W, (float)H },
        { in.proj[0], in.proj[5], in.proj[8], in.proj[9] },
        { in.depthA, in.depthB, in.farLimit, 1 },
    };
    // a frame: the ground (drawn by a light-reading model shader, with whatever
    // lights its draw is handed), then the pass
    auto drawGround = [&](const float (*drawLights)[4]) {
        dev->SetRenderTarget(0, scene);
        dev->SetDepthStencilSurface(depth);
        dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(128, 128, 128), 1.0f, 0);
        dev->BeginScene();
        dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        dev->SetVertexDeclaration(decl);
        dev->SetStreamSource(0, vb, 0, 16);
        dev->SetPixelShader(geoPs);
        dev->SetVertexShader(drawLights ? litVs : plainVs);
        dev->SetVertexShaderConstantF(2, &projCols[0][0], 4);
        dev->SetVertexShaderConstantF(31, &mvCols[0][0], 3);
        if (drawLights) dev->SetVertexShaderConstantF(17, &drawLights[0][0], 11);
        dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 2);
        dev->EndScene();
    };
    auto runPass = [&]() {
        ++g_frameNo;
        dev->BeginScene();
        g_inPass = true;
        dev->SetDepthStencilSurface(NULL);
        dev->SetRenderTarget(0, scene);
        dev->SetViewport(&vp);
        SetPassStates(dev);
        dev->SetTexture(0, depthTex);
        RenderPointLights(dev, in, &base[0][0]);
        dev->SetTexture(0, NULL);
        dev->SetDepthStencilSurface(depth);
        g_inPass = false;
        dev->EndScene();
    };
    int ux, uy, fx, fy, sx, sy;
    ToPixel(Vec{ 10, 0, 0 }, ux, uy);       // under the light
    ToPixel(Vec{ 40, 12, 0 }, fx, fy);      // 30 yd away
    sx = W / 2; sy = 5;                     // sky
    float before[3][3];
    drawGround(NULL);
    Pixel(dev, scene, ux, uy, before[0]);
    Pixel(dev, scene, fx, fy, before[1]);
    Pixel(dev, scene, sx, sy, before[2]);
    g_plStrength = 0.0f;
    runPass();
    float c0[3];
    Pixel(dev, scene, ux, uy, c0);
    Check("strength 0 leaves the frame as it is", fabsf(c0[0] - before[0][0]) < 0.01f, c0[0] - before[0][0]);
    g_plStrength = 1.0f;
    drawGround(NULL);
    runPass();
    Check("one light drawn", g_plLastUsed == 1, (float)g_plLastUsed);
    float after[3][3];
    Pixel(dev, scene, ux, uy, after[0]);
    Pixel(dev, scene, fx, fy, after[1]);
    Pixel(dev, scene, sx, sy, after[2]);
    printf("  under the light %.3f %.3f %.3f -> %.3f %.3f %.3f\n", before[0][0], before[0][1], before[0][2],
           after[0][0], after[0][1], after[0][2]);
    Check("ground under the light turns redder (> +0.15)", after[0][0] - before[0][0] > 0.15f,
          after[0][0] - before[0][0]);
    Check("its green and blue barely move (red light)", fabsf(after[0][1] - before[0][1]) < 0.01f &&
          fabsf(after[0][2] - before[0][2]) < 0.01f, after[0][1] - before[0][1]);
    float farD = fabsf(after[1][0] - before[1][0]) + fabsf(after[1][1] - before[1][1]) + fabsf(after[1][2] - before[1][2]);
    Check("ground beyond the radius is untouched", farD < 0.01f, farD);
    float skyD = fabsf(after[2][0] - before[2][0]) + fabsf(after[2][1] - before[2][1]) + fabsf(after[2][2] - before[2][2]);
    Check("the sky is untouched", skyD < 0.01f, skyD);

    // ---- stable across draw order: the frame looks the same whatever drew
    // before the pass, with which lights, and however the grid is linked
    printf("draw order\n");
    {
        BYTE* second = (BYTE*)calloc(1, 0x80);
        MakeLight(second, Vec{ 12, 3, 1 }, 0, 0.6f, 0.2f);
        Link(grid, second, 0);                     // same cell, linked after the model's (walked first)
        // reference frame: no light-reading draw before the pass
        Vec probe[3] = { { 10, 0, 0 }, { 12, 3, 0 }, { 11, 1.5f, 0 } };
        float ref[3][3], got[3][3];
        drawGround(NULL);
        runPass();
        for (int i = 0; i < 3; ++i) { int px, py; ToPixel(probe[i], px, py); Pixel(dev, scene, px, py, ref[i]); }
        float worst = 0;
        auto compare = [&]() {
            for (int i = 0; i < 3; ++i) {
                int px, py; ToPixel(probe[i], px, py); Pixel(dev, scene, px, py, got[i]);
                for (int k = 0; k < 3; ++k) worst = fabsf(got[i][k] - ref[i][k]) > worst ? fabsf(got[i][k] - ref[i][k]) : worst;
            }
        };
        // the ground drawn by a model shader handed a different light (blue, elsewhere)
        float drawn[11][4] = {};
        Vec bv = ToView(Vec{ 11, 1, 1 });
        drawn[0][2] = 1; drawn[4][0] = bv.x; drawn[4][1] = bv.y; drawn[4][2] = bv.z;
        drawn[8][0] = 1; drawn[10][0] = 1;
        drawGround(drawn);
        runPass();
        compare();
        Check("a model drawing other lights before the pass changes nothing", worst == 0.0f, worst);
        // the grid linked the other way round
        worst = 0;
        grid[0] = NULL;
        Link(grid, second, 0);
        Link(grid, L, 0);                          // now the model's is walked first
        drawGround(NULL);
        runPass();
        compare();
        Check("the same lights linked in another order: the same frame", worst == 0.0f, worst);
        // many frames, the same scene: steady
        worst = 0;
        for (int f = 0; f < 30; ++f) {
            drawGround((f & 1) ? drawn : NULL);
            runPass();
            compare();
        }
        Check("30 frames, alternating draws: not a level of flicker", worst == 0.0f, worst);
        grid[0] = NULL;
        Link(grid, L, 0);
    }

    // ---- falloff like Forever: full out to the start, a smoothstep to 0 at
    // the end; flat near the light (the grey view: gain x 0.25)
    printf("falloff\n");
    {
        MakeLight(L, Vec{ 20, 0, 3 }, 1, 1, 1);    // a white lamp 3 yd up, start 4, end 9 from its block
        attStart = 4.0f; attEnd = 9.0f;
        collect();
        g_plDebug = 1;
        drawGround(NULL);
        runPass();
        float lit = in.ambL + 0.5f * in.dirL;
        float gainK = 1.0f / (lit > 0.25f ? lit : 0.25f);
        float worst = 0;
        float flatNear[2] = { 0, 0 };
        const float ys[] = { 0.0f, 1.5f, 3.0f, 4.5f, 6.0f, 7.5f, 8.2f, 9.5f, 12.0f };
        for (int i = 0; i < (int)(sizeof(ys) / sizeof(ys[0])); ++i) {
            int px, py; ToPixel(Vec{ 20, ys[i], 0 }, px, py);   // across the view, beside the lamp
            Vec gp = PixelToGround(px, py);                     // where that pixel's centre is
            float got[3]; Pixel(dev, scene, px, py, got);
            float dx = gp.x - 20, dy = gp.y;
            float dist = sqrtf(dx * dx + dy * dy + 9.0f);
            float t = (dist - 4.0f) / 5.0f; t = t < 0 ? 0 : t > 1 ? 1 : t;
            float fall = 1 - t * t * (3 - 2 * t);
            float ndl = 3.0f / dist * 0.85f + 0.15f;
            float want = fall * ndl * gainK * 0.25f;
            want = want > 1 ? 1 : want;
            printf("  %5.2f yd from the light: %.3f, expected %.3f\n", dist, got[0], want);
            float e = fabsf(got[0] - want);
            worst = e > worst ? e : worst;
            if (i < 2) flatNear[i] = got[0] / ndl;
        }
        Check("the lit ground follows smoothstep(start, end) x N.L", worst < 0.02f, worst);
        Check("inside the start the light is flat (no blow-up near it)",
              fabsf(flatNear[0] - flatNear[1]) < 0.02f, flatNear[0] - flatNear[1]);
        g_plDebug = 0;
        MakeLight(L, lightW, 1, 0, 0);
        attStart = 2.0f; attEnd = 6.0f;
        collect();
    }

    // ---- per screen tile: 40 lights over the whole screen, 32 a tile
    printf("tiles\n");
    {
        BYTE* many = (BYTE*)calloc(40, 0x80);
        for (int i = 0; i < 40; ++i) {
            BYTE* m = many + i * 0x80;
            MakeLight(m, Vec{ 0.5f, -1.0f + 0.05f * i, 2.5f }, 0.02f, 0.02f, 0.02f);   // at the camera: all over the screen
            Link(grid, m, 100 + i);
        }
        drawGround(NULL);
        runPass();
        int rows = (H + kPlTile - 1) / kPlTile;
        Check("41 lights in view", g_plLastUsed == 41, (float)g_plLastUsed);
        Check("each tile takes 32: 4 draws a row of tiles", g_plLastDraws == rows * 4, (float)g_plLastDraws);
        for (int i = 0; i < 40; ++i) grid[100 + i] = NULL;
        for (int f = 0; f < kPlHold; ++f) collect();   // past their hold
        drawGround(NULL);
        runPass();
        Check("the lamp alone: one draw for its tiles", g_plLastUsed == 1 && g_plLastDraws >= 1 &&
              g_plLastDraws <= rows, (float)g_plLastDraws);
    }

    // texture normal maps (normalmaps.cpp's G-buffer at s7, c53): a slope rising
    // toward screen right tilts the ground's normals left, so ground left of the
    // light (screen) turns from it and darkens, ground right of it brightens
    printf("texture normal maps\n");
    {
        int lx, ly, rx2, ry2;
        ToPixel(Vec{ 10, 2, 0 }, lx, ly);       // screen left of the light
        ToPixel(Vec{ 10, -2, 0 }, rx2, ry2);    // screen right
        g_plDebug = 1;
        const float off[4] = { 0, 0, 0, 0 };
        dev->SetPixelShaderConstantF(53, off, 1);
        drawGround(NULL);
        runPass();
        float l0[3], r0[3], l1[3], r1[3];
        Pixel(dev, scene, lx, ly, l0);
        Pixel(dev, scene, rx2, ry2, r0);
        IDirect3DTexture9* gb = NULL;
        dev->CreateTexture(W, H, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &gb, NULL);
        D3DLOCKED_RECT lr;
        gb->LockRect(0, &lr, NULL, 0);
        for (UINT y = 0; y < H; ++y)
            for (UINT x = 0; x < W; ++x)
                ((DWORD*)((BYTE*)lr.pBits + y * lr.Pitch))[x] = 0xFFBF8080;   // slope x +1, gloss 0.5, written
        gb->UnlockRect(0);
        dev->SetTexture(7, gb);
        dev->SetSamplerState(7, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(7, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(7, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        const float on[4] = { 1, 1, 80, 1.0f / 170 };
        dev->SetPixelShaderConstantF(53, on, 1);
        drawGround(NULL);
        runPass();
        Pixel(dev, scene, lx, ly, l1);
        Pixel(dev, scene, rx2, ry2, r1);
        printf("  left %.3f -> %.3f, right %.3f -> %.3f\n", l0[0], l1[0], r0[0], r1[0]);
        Check("maps: ground sloping away from the light darkens", l1[0] < l0[0] - 0.006f, l1[0] - l0[0]);
        Check("maps: ground sloping toward it brightens", r1[0] > r0[0] + 0.006f, r1[0] - r0[0]);
        dev->SetTexture(7, NULL);
        dev->SetPixelShaderConstantF(53, off, 1);
        gb->Release();
        g_plDebug = 0;
    }

    printf("\n%s (%d failure%s)\n", g_failures ? "FAILED" : "ALL PASS", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
