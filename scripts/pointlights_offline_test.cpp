// pointlights_offline_test.cpp - runs lighting.cpp's point lights with no game:
// the real device hooks (shader classification, constant tracking, the harvest
// at each draw, Present starting a new list), the real conversion into our view
// space, the real pass and PS_PointLights, on a synthetic ground plane.
//
// The ground is drawn the way the client draws a model: a vertex shader laid out
// like Diffuse_T1 (view space from c31..c33, the projection's columns in c2..c5)
// that reads point lights from c17..c27. One red light 1 yd above the ground,
// set in c17/c21/c25..c27 and drawn twice (it must be merged), an empty slot,
// a light under another camera (another projection: left out), and the same
// light in a view space with z flipped (the conversion must land it on the same
// spot).
//
// Checks:
//   shaders: the lit model shader reads 4 lights, a plain one none
//   harvest: duplicates merged, empty slots skipped, Present clears the list
//   conversion: the flipped-z view space gives the same light position
//   pass: ground under the light turns redder (green, blue barely move); ground
//         beyond the radius, and the sky, are untouched; strength 0 = untouched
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
    printf("shaders\n");
    VsSlot* ls = VsFind(litVs, false);
    VsSlot* ps = VsFind(plainVs, false);
    Check("the lit model shader reads 4 point lights", ls && ls->lights == 4, ls ? (float)ls->lights : -1.0f);
    Check("a shader without lights reads none", ps && ps->lights == 0, ps ? (float)ps->lights : -1.0f);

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

    // lights: slot 0 red, 1 yd over the ground 10 yd ahead; slots 1..3 empty
    Vec lightW = { 10, 0, 1 };
    Vec lightV = ToView(lightW);
    float lights[11][4] = {};
    lights[0][0] = 1.0f;                                   // c17: colour
    lights[4][0] = lightV.x; lights[4][1] = lightV.y; lights[4][2] = lightV.z; lights[4][3] = 1;   // c21
    lights[8][0] = 1.0f;  lights[8][1] = 1; lights[8][2] = 1; lights[8][3] = 1;    // c25 constant
    lights[9][0] = 0.0f;                                   // c26 linear
    lights[10][0] = 1.0f;                                  // c27 quadratic -> radius 7 yd

    printf("harvest\n");
    dev->Present(NULL, NULL, NULL, NULL);                  // a new frame: an empty list
    dev->SetRenderTarget(0, scene);
    dev->SetDepthStencilSurface(depth);
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(40, 60, 90), 1.0f, 0);
    dev->BeginScene();
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetVertexDeclaration(decl);
    dev->SetStreamSource(0, vb, 0, 16);
    dev->SetPixelShader(geoPs);
    dev->SetVertexShader(litVs);
    dev->SetVertexShaderConstantF(2, &projCols[0][0], 4);
    dev->SetVertexShaderConstantF(31, &mvCols[0][0], 3);
    dev->SetVertexShaderConstantF(17, &lights[0][0], 11);
    dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 2);
    dev->SetVertexShaderConstantF(17, &lights[0][0], 11);  // the same light for the next model
    dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 2);
    Check("the same light from two draws is one light", g_plCount == 1, (float)g_plCount);
    // a portrait-style camera: another projection, another light
    float otherCols[4][4];
    memcpy(otherCols, projCols, sizeof(otherCols));
    otherCols[0][0] *= 2.0f; otherCols[1][1] *= 2.0f;
    float other[11][4];
    memcpy(other, lights, sizeof(other));
    other[0][0] = 0; other[0][2] = 1;                      // blue
    dev->SetVertexShaderConstantF(2, &otherCols[0][0], 4);
    dev->SetVertexShaderConstantF(17, &other[0][0], 11);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
    dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 2);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetVertexShaderConstantF(2, &projCols[0][0], 4);
    Check("a light under another camera is still collected", g_plCount == 2, (float)g_plCount);
    dev->EndScene();

    // the frame's inputs, as RunPass gathers them
    FrameInputs in = {};
    D3DVIEWPORT9 vp = { 0, 0, W, H, 0, 1 };
    in.vp = vp;
    memcpy(in.proj, g_proj, sizeof(in.proj));
    in.depthA = (1.0f + g_proj[10]) * 0.5f;
    in.depthB = g_proj[14] * 0.5f;
    in.farLimit = 490.0f;
    in.ambL = 0.4f; in.dirL = 0.6f;

    printf("conversion\n");
    PlUse use[32];
    int n = PlPrepare(in, use, 32);
    Check("the other camera's light is left out", n == 1 && g_plLastOther == 1, (float)n);
    float err = n ? fabsf(use[0].v[0] - lightV.x) + fabsf(use[0].v[1] - lightV.y) + fabsf(use[0].v[2] - lightV.z) : 99;
    Check("the light lands where it was set (view space)", err < 1e-3f, err);
    Check("radius from the attenuation (7 yd)", n && fabsf(use[0].r - 7.0f) < 0.01f, n ? use[0].r : 0);
    // the same light in a view space with z flipped (projection's z column flipped with it)
    PlLight saved = g_pl[0];
    for (int i = 0; i < 4; ++i) {
        g_pl[0].c2[2] = -saved.c2[2]; g_pl[0].c3[2] = -saved.c3[2]; g_pl[0].c5[2] = -saved.c5[2];
    }
    g_pl[0].L[2] = -saved.L[2];
    n = PlPrepare(in, use, 32);
    err = n ? fabsf(use[0].v[0] - lightV.x) + fabsf(use[0].v[1] - lightV.y) + fabsf(use[0].v[2] - lightV.z) : 99;
    Check("a flipped-z view space gives the same position", err < 1e-3f, err);
    g_pl[0] = saved;

    // the pass, the way RenderLighting runs it after the composite
    printf("pass\n");
    int ux, uy, fx, fy, sx, sy;
    ToPixel(Vec{ 10, 0, 0 }, ux, uy);       // under the light
    ToPixel(Vec{ 40, 12, 0 }, fx, fy);      // 30 yd away
    sx = W / 2; sy = 5;                     // sky
    float before[3][3];
    Pixel(dev, scene, ux, uy, before[0]);
    Pixel(dev, scene, fx, fy, before[1]);
    Pixel(dev, scene, sx, sy, before[2]);
    if (!EnsureObjects(dev, W, H)) { printf("EnsureObjects failed\n"); return 2; }
    const float base[4][4] = {
        { (float)W, (float)H, 1.0f / W, 1.0f / H },
        { 0, 0, (float)W, (float)H },
        { in.proj[0], in.proj[5], in.proj[8], in.proj[9] },
        { in.depthA, in.depthB, in.farLimit, 1 },
    };
    auto runPass = [&]() {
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
    g_plStrength = 0.0f;
    runPass();
    float c0[3];
    Pixel(dev, scene, ux, uy, c0);
    Check("strength 0 leaves the frame as it is", fabsf(c0[0] - before[0][0]) < 0.01f, c0[0] - before[0][0]);
    g_plStrength = 1.0f;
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

    printf("next frame\n");
    dev->Present(NULL, NULL, NULL, NULL);
    Check("Present starts an empty list", g_plCount == 0, (float)g_plCount);

    printf("\n%s (%d failure%s)\n", g_failures ? "FAILED" : "ALL PASS", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
