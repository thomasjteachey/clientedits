// lighting_offline_test.cpp - runs lighting.cpp's real shaders and pass setup on
// a synthetic scene, no game needed: a ground plane and a 2 x 2 x 4 yd box,
// drawn into an INTZ depth texture with the client's conventions (row vectors,
// GL-style projection with w = +view z, then z mapped to 0..1 as CGxDevice does),
// lit by a sun behind the box so its shadow falls toward the camera.
//
// Checks, at pixels found by projecting known world points:
//   sky                       -> AO 1, shadow 1
//   open ground               -> AO ~1, shadow 1
//   ground at the box's foot  -> AO < 1
//   ground in the box shadow  -> shadow < 1
//   the box face toward the camera (faces away from the sun) -> shadow 1
//   and the composite (R * G after the filter) on a white target agrees.
//
// Build + run: scripts\lighting_offline_test.bat
#include "../src/lighting.cpp"
#include <d3dcommon.h>     // ID3DBlob, for compiling the test's geometry shaders
#pragma comment(lib, "d3d9.lib")
#pragma comment(lib, "user32.lib")

static const UINT W = 320, H = 200;
static int g_failures = 0;

static void Check(const char* what, bool ok, float v)
{
    printf("  [%s] %-52s v=%.3f\n", ok ? "PASS" : "FAIL", what, v);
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

// vs_3_0: world position -> clip with the client's matrices, GL z -> D3D z.
static const char kGeoVsSrc[] =
    "row_major float4x4 cV : register(c0); row_major float4x4 cP : register(c4);"
    "float4 main(float4 p : POSITION) : POSITION {"
    "  float4 c = mul(mul(float4(p.xyz, 1), cV), cP); c.z = (c.z + c.w) * 0.5; return c; }";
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

int main()
{
    GetCurrentDirectoryA(MAX_PATH, g_dir);
    strcat_s(g_dir, "\\");
    ReadSettings();
    g_logLeft = 0;
    BuildCamera();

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

    ID3DBlob *vsb = NULL, *psb = NULL, *err = NULL;
    if (FAILED(compile(kGeoVsSrc, sizeof(kGeoVsSrc) - 1, "geo", NULL, NULL, "main", "vs_3_0", 0, 0, &vsb, &err)) ||
        FAILED(compile(kGeoPsSrc, sizeof(kGeoPsSrc) - 1, "geo", NULL, NULL, "main", "ps_3_0", 0, 0, &psb, &err))) {
        printf("geometry shader compile failed: %s\n", err ? (const char*)err->GetBufferPointer() : "?");
        return 2;
    }
    IDirect3DVertexShader9* geoVs = NULL; IDirect3DPixelShader9* geoPs = NULL;
    dev->CreateVertexShader((const DWORD*)vsb->GetBufferPointer(), &geoVs);
    dev->CreatePixelShader((const DWORD*)psb->GetBufferPointer(), &geoPs);

    // ground + box (x 9..11, y -1..1, z 0..4) as triangles
    float tris[14 * 3][4];
    int n = 0;
    auto quad = [&](Vec a, Vec b, Vec c, Vec d) {
        Vec q[6] = { a, b, c, a, c, d };
        for (int i = 0; i < 6; ++i) { tris[n][0] = q[i].x; tris[n][1] = q[i].y; tris[n][2] = q[i].z; tris[n][3] = 1; ++n; }
    };
    quad(Vec{ -50, -60, 0 }, Vec{ 200, -60, 0 }, Vec{ 200, 60, 0 }, Vec{ -50, 60, 0 });
    float x0 = 9, x1 = 11, y0 = -1, y1 = 1, z1 = 4;
    quad(Vec{ x0, y0, 0 }, Vec{ x0, y1, 0 }, Vec{ x0, y1, z1 }, Vec{ x0, y0, z1 });   // front (toward camera)
    quad(Vec{ x1, y0, 0 }, Vec{ x1, y1, 0 }, Vec{ x1, y1, z1 }, Vec{ x1, y0, z1 });
    quad(Vec{ x0, y0, 0 }, Vec{ x1, y0, 0 }, Vec{ x1, y0, z1 }, Vec{ x0, y0, z1 });
    quad(Vec{ x0, y1, 0 }, Vec{ x1, y1, 0 }, Vec{ x1, y1, z1 }, Vec{ x0, y1, z1 });
    quad(Vec{ x0, y0, z1 }, Vec{ x1, y0, z1 }, Vec{ x1, y1, z1 }, Vec{ x0, y1, z1 });

    if (!EnsureObjects(dev, W, H)) { printf("EnsureObjects failed\n"); return 2; }

    dev->BeginScene();
    dev->SetRenderTarget(0, scene);
    dev->SetDepthStencilSurface(depth);
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFFFFFFFF, 1.0f, 0);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
    dev->SetVertexDeclaration(g_decl);
    dev->SetVertexShader(geoVs);
    dev->SetPixelShader(geoPs);
    dev->SetVertexShaderConstantF(0, g_view, 4);
    dev->SetVertexShaderConstantF(4, g_proj, 4);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, n / 3, tris, sizeof(tris[0]));
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);

    // The pass, with RunPass's constants. Sun behind the box (toward +x), high.
    Vec sunW = Norm(Vec{ 0.5f, 0.0f, 0.8f });
    Vec sunV = Norm(Vec{ sunW.x * g_view[0] + sunW.y * g_view[4] + sunW.z * g_view[8],
                         sunW.x * g_view[1] + sunW.y * g_view[5] + sunW.z * g_view[9],
                         sunW.x * g_view[2] + sunW.y * g_view[6] + sunW.z * g_view[10] });
    float depthA = (1.0f + g_proj[10]) * 0.5f, depthB = g_proj[14] * 0.5f;
    const float c[10][4] = {
        { (float)W, (float)H, 1.0f / W, 1.0f / H },
        { 0, 0, (float)W, (float)H },
        { g_proj[0], g_proj[5], g_proj[8], g_proj[9] },
        { depthA, depthB, 490.0f, (float)g_lowW / W },
        { sunV.x, sunV.y, sunV.z, 0.7f },
        { g_aoRadius, g_aoStrength, g_shLength, g_shThickness },
        { g_aoFadeStart, g_aoFadeEnd, g_shFadeStart, g_shFadeEnd },
        { 0.4f, 0.6f, 0.0f, 0.0f },
        { (float)g_lowW, (float)g_lowH, 1.0f / g_lowW, 1.0f / g_lowH },
        { (float)g_aoSamples, (float)g_shSteps, g_normalBias, 0.0f },
    };
    dev->SetDepthStencilSurface(NULL);
    dev->SetRenderTarget(0, g_lowSurf);
    D3DVIEWPORT9 lowVp = { 0, 0, g_lowW, g_lowH, 0, 1 };
    dev->SetViewport(&lowVp);
    SetPassStates(dev);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetTexture(0, depthTex);
    dev->SetPixelShader(g_psOcc);
    dev->SetPixelShaderConstantF(0, &c[0][0], 10);
    DrawFullScreen(dev);

    dev->SetRenderTarget(0, scene);
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFFFFFFFF, 1.0f, 0);
    D3DVIEWPORT9 vp = { 0, 0, W, H, 0, 1 };
    dev->SetViewport(&vp);
    dev->SetTexture(1, g_lowTex);
    dev->SetPixelShader(g_psCmp);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 7);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
    DrawFullScreen(dev);
    dev->EndScene();

    IDirect3DSurface9* low = Readback(dev, g_lowSurf, g_lowW, g_lowH);
    IDirect3DSurface9* out = Readback(dev, scene, W, H);
    float scale = (float)g_lowW / W;
    auto at = [&](const char* what, Vec p, float& ao, float& sh, float& comp) {
        int px, py;
        ToPixel(p, px, py);
        int lx = (int)(px * scale), ly = (int)(py * scale);
        ao = Channel(low, lx, ly, 16);
        sh = Channel(low, lx, ly, 8);
        comp = Channel(out, px, py, 16);
        printf("  %-28s pixel %3d,%3d  ao %.3f  shadow %.3f  composite %.3f  (n.l %.2f hit %.2f)\n", what, px, py,
               ao, sh, comp, Channel(low, lx, ly, 0), Channel(low, lx, ly, 24));
    };

    printf("Lighting offline test (%ux%u, pass 1 at %ux%u)\n", W, H, g_lowW, g_lowH);
    printf("  settings: AO %.2f x %.2f yd, %d samples; shadow %.2f, %.1f yd, %.2f thick, %d steps, bias %.2f\n",
           g_aoStrength, g_aoRadius, g_aoSamples, g_shStrength, g_shLength, g_shThickness, g_shSteps, g_normalBias);
    float ao, sh, comp;
    at("sky", Vec{ 400, 0, 120 }, ao, sh, comp);
    Check("sky: no occlusion, no shadow", ao > 0.99f && sh > 0.99f && comp > 0.99f, ao * sh);
    at("open ground", Vec{ 6, 4, 0 }, ao, sh, comp);
    Check("open ground: no shadow", sh > 0.99f, sh);
    Check("open ground: little occlusion", ao > 0.9f, ao);
    at("ground at the box's foot", Vec{ 8.75f, 0.5f, 0 }, ao, sh, comp);
    {
        int px, py;
        ToPixel(Vec{ 8.75f, 0.5f, 0 }, px, py);
        float darkest = 1;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                darkest = min(darkest, Channel(low, (int)(px * scale) + dx, (int)(py * scale) + dy, 16));
        Check("box foot: occluded (darkest of 3x3 texels)", darkest < 0.9f, darkest);
    }
    at("ground in the box shadow", Vec{ 7.8f, 0.2f, 0 }, ao, sh, comp);
    Check("box shadow: shadowed", sh < 0.8f, sh);
    Check("box shadow: composite darker than open ground", comp < 0.8f, comp);
    at("box face toward the camera", Vec{ 9, 0.3f, 3 }, ao, sh, comp);
    Check("box front faces away from the sun: no shadow", sh > 0.99f, sh);

    // composite.bmp: the multiplier over the whole frame; terms.bmp: pass 1
    // (R = AO, G = shadow, B = N.L, A = hit) - for a look by eye
    for (int img = 0; img < 2; ++img) {
        IDirect3DSurface9* src = img ? low : out;
        UINT W = img ? g_lowW : ::W, H = img ? g_lowH : ::H;
        D3DLOCKED_RECT lr;
        src->LockRect(&lr, NULL, D3DLOCK_READONLY);
        FILE* f = NULL;
        fopen_s(&f, img ? "terms.bmp" : "composite.bmp", "wb");
        if (f) {
            BITMAPFILEHEADER fh = {};
            BITMAPINFOHEADER ih = {};
            ih.biSize = sizeof(ih); ih.biWidth = W; ih.biHeight = -(LONG)H; ih.biPlanes = 1;
            ih.biBitCount = 32; ih.biCompression = BI_RGB;
            fh.bfType = 0x4D42; fh.bfOffBits = sizeof(fh) + sizeof(ih);
            fh.bfSize = fh.bfOffBits + W * H * 4;
            fwrite(&fh, sizeof(fh), 1, f);
            fwrite(&ih, sizeof(ih), 1, f);
            for (UINT y = 0; y < H; ++y)
                fwrite((BYTE*)lr.pBits + y * lr.Pitch, 4, W, f);
            fclose(f);
        }
        src->UnlockRect();
    }
    low->Release(); out->Release();
    printf("\n%s (%d failure%s)\n", g_failures ? "FAILED" : "ALL PASS", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
