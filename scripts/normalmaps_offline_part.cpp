// normalmaps_offline_part.cpp - the normalmaps.cpp half of the materials offline
// test (its own translation unit: both modules have file-static helpers of the
// same names). materials_offline_test.cpp drives it.
//
// Checks (on a real D3D9 device, no game):
//   names     a fake CGxTex whose owner holds "World\Foo\Bar.blp" tags its texture.
//   blp       BLP2 A8R8G8B8 without alpha loads with gloss 0.5; DXT1 is re-blocked as DXT5.
//   trailer   a pack map's trailer (made for a 64x64 DXT1 diffuse, CRC of its
//             16x16 level) matches that texture, not a changed or bigger one.
//   generate  a texture whose brightness rises along u gets a map tilting toward -u.
//   patch     a ps_3_0 world shader (texld from s0 off v0) gets both variants; a
//             ps_2_0 one and one without a texture only the zero variant.
//   draw      a wall drawn through NormalMaps_BeforeDraw / AfterDraw writes the
//             G-buffer (slopes along screen x where the texture rises and falls,
//             a = 1), the device state is back afterwards, and a zero-variant draw
//             over it clears a.
//   layers    a terrain-like shader (two layers lrp'd by a weight texture, the
//             second layer's coordinates mirrored): the G-buffer follows the
//             blend - weight 0 gives layer 0's slope, weight 1 layer 1's (the
//             opposite sign); the unnamed weight texture gets no map.
#include "../src/normalmaps.cpp"
#include <d3dcompiler.h>

bool RenderScale_IsWorldTarget(IDirect3DDevice9*, IDirect3DSurface9*) { return true; }

typedef void (*CheckFn)(const char* what, bool ok, double v);
typedef HRESULT (WINAPI* D3DCompile_t)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR,
                                       LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

static D3DCompile_t g_compile = NULL;
static IDirect3DVertexShader9* g_tVs = NULL;
static IDirect3DPixelShader9*  g_tPsTex = NULL;     // ps_3_0: flat colour (c0) + a trace of tex2D(s0, uv)
static IDirect3DPixelShader9*  g_tPsFlat = NULL;    // ps_3_0: c0 only
static IDirect3DTexture9*      g_tStripes = NULL;   // 64x64, brightness rising and falling along u
static IDirect3DVertexDeclaration9* g_tDecl = NULL;
static IDirect3DVertexShader9* g_tVsLayer = NULL;   // uv, mirrored uv, uv
static IDirect3DPixelShader9*  g_tPsLayer = NULL;   // lerp(s0, s1, s2.x) * c0
static IDirect3DTexture9*      g_tWeight = NULL;    // 1x1, unnamed

static ID3DBlob* Compile(const char* src, const char* target)
{
    if (!g_compile) return NULL;
    ID3DBlob *code = NULL, *err = NULL;
    HRESULT hr = g_compile(src, strlen(src), "test", NULL, NULL, "main", target, 0, 0, &code, &err);
    if (FAILED(hr)) {
        if (err) { printf("    %s: %s\n", target, (const char*)err->GetBufferPointer()); err->Release(); }
        return NULL;
    }
    if (err) err->Release();
    return code;
}

static const char kVsSrc[] =
    "struct O { float4 p : POSITION; float2 uv : TEXCOORD0; };\n"
    "O main(float4 p : POSITION, float2 uv : TEXCOORD0) { O o; o.p = p; o.uv = uv; return o; }\n";
static const char kPsTexSrc[] =
    "sampler2D s0 : register(s0); float4 cFlat : register(c0);\n"
    "float4 main(float2 uv : TEXCOORD0) : COLOR { return float4(cFlat.rgb + tex2D(s0, uv).rgb * 0.0001, 1); }\n";
static const char kVsLayerSrc[] =
    "struct O { float4 p : POSITION; float2 a : TEXCOORD0; float2 b : TEXCOORD1; float2 c : TEXCOORD2; };\n"
    "O main(float4 p : POSITION, float2 uv : TEXCOORD0) { O o; o.p = p; o.a = uv; o.b = float2(1 - uv.x, uv.y);"
    " o.c = uv; return o; }\n";
static const char kPsLayerSrc[] =
    "sampler2D s0 : register(s0); sampler2D s1 : register(s1); sampler2D s2 : register(s2);"
    " float4 cTint : register(c0);\n"
    "float4 main(float2 a : TEXCOORD0, float2 b : TEXCOORD1, float2 c : TEXCOORD2) : COLOR {"
    " float4 m = lerp(tex2D(s0, a), tex2D(s1, b), tex2D(s2, c).x); return float4(m.rgb * cTint.rgb, 1); }\n";
static const char kPsFlatSrc[] =
    "float4 cFlat : register(c0);\n"
    "float4 main() : COLOR { return cFlat; }\n";

static float StripeU(float u) { return 0.45f + 0.2f * sinf(6.2831853f * u * 4.0f); }   // 4 periods across

static void TestNames(CheckFn check)
{
    BYTE owner[0x6C + 64] = {};
    strcpy_s((char*)owner + kCTex_Name, 64, "World\\Foo\\Bar.blp");
    BYTE gx[0x40] = {};
    *(void**)(gx + kGxTex_User) = owner;
    *(DWORD*)(gx + kGxTex_Callback) = 0x006A2D80;
    *(IDirect3DBaseTexture9**)(gx + kGxTex_D3D) = g_tStripes;
    TagTexture(gx);
    char name[MAX_PATH] = {};
    DWORD n = sizeof(name);
    bool ok = SUCCEEDED(g_tStripes->GetPrivateData(kGuidName, name, &n)) && strcmp(name, "World\\Foo\\Bar.blp") == 0;
    check("names: a CGxTex's CTexture path lands on its texture", ok, (double)n);
    // a render target's owner (no .blp) is left alone
    strcpy_s((char*)owner + kCTex_Name, 64, "RenderTarget");
    IDirect3DTexture9* other = NULL;
    g_dev->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &other, NULL);
    *(IDirect3DBaseTexture9**)(gx + kGxTex_D3D) = other;
    TagTexture(gx);
    n = sizeof(name);
    check("names: a texture that is not a BLP gets none", FAILED(other->GetPrivateData(kGuidName, name, &n)), 0);
    other->Release();
}

static void TestBlp(CheckFn check)
{
    // BLP2, 4x4, A8R8G8B8 (compression 3), no alpha, one level
    static BYTE blp[1172 + 64 + 32];
    memset(blp, 0, sizeof(blp));
    memcpy(blp, "BLP2", 4);
    *(DWORD*)(blp + 4) = 1;
    blp[8] = 3; blp[9] = 0; blp[10] = 0; blp[11] = 0;
    *(UINT*)(blp + 12) = 4; *(UINT*)(blp + 16) = 4;
    *(DWORD*)(blp + 20) = 1172; *(DWORD*)(blp + 84) = 64;
    for (int i = 0; i < 16; ++i) *(DWORD*)(blp + 1172 + i * 4) = 0xFF4080C0;
    IDirect3DTexture9* t = LoadBlp(g_dev, blp, 1172 + 64);
    float a = -1, r = -1;
    D3DLOCKED_RECT lr;
    if (t && SUCCEEDED(t->LockRect(0, &lr, NULL, D3DLOCK_READONLY))) {
        a = ((BYTE*)lr.pBits)[3] / 255.0f; r = ((BYTE*)lr.pBits)[2] / 255.0f;
        t->UnlockRect(0);
    }
    check("blp: A8R8G8B8 without alpha loads, gloss 0.5", t && fabsf(a - 0.502f) < 0.01f && fabsf(r - 0.251f) < 0.01f,
          a);
    if (t) t->Release();
    // DXT1 (compression 2, alpha type 0), 4x4: one 8-byte block
    blp[8] = 2; blp[9] = 0; blp[10] = 0;
    *(DWORD*)(blp + 84) = 8;
    t = LoadBlp(g_dev, blp, 1172 + 8);
    D3DSURFACE_DESC d = {};
    if (t) t->GetLevelDesc(0, &d);
    check("blp: DXT1 loads re-blocked as DXT5 (gloss 0.5)", t && d.Format == D3DFMT_DXT5, (double)d.Format);
    if (t) t->Release();
    check("blp: a truncated file is refused", LoadBlp(g_dev, blp, 1000) == NULL, 0);
}

static void TestTrailer(CheckFn check)
{
    IDirect3DTexture9* d = NULL;
    if (FAILED(g_dev->CreateTexture(64, 64, 0, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &d, NULL))) {
        check("trailer: a DXT1 test texture", false, 0);
        return;
    }
    for (UINT l = 0; l < d->GetLevelCount(); ++l) {
        D3DSURFACE_DESC ld;
        d->GetLevelDesc(l, &ld);
        D3DLOCKED_RECT lr;
        d->LockRect(l, &lr, NULL, 0);
        UINT bw = (ld.Width + 3) / 4, bh = (ld.Height + 3) / 4;
        for (UINT y = 0; y < bh; ++y)
            for (UINT x = 0; x < bw * 8; ++x) ((BYTE*)lr.pBits)[y * lr.Pitch + x] = (BYTE)(x * 7 + y * 13 + l);
        d->UnlockRect(l);
    }
    // the 16x16 level (2): 4 rows of 4 blocks, as the pack's CRC covers it
    BYTE blocks[128];
    for (UINT y = 0; y < 4; ++y)
        for (UINT x = 0; x < 32; ++x) blocks[y * 32 + x] = (BYTE)(x * 7 + y * 13 + 2);
    DWORD crc = Crc32(0, blocks, sizeof(blocks));
    static BYTE file[1172 + 24];
    memset(file, 0, sizeof(file));
    BYTE* t = file + 1172;
    memcpy(t, "CNM1", 4);
    WORD dims[4] = { 64, 64, 16, 16 };
    memcpy(t + 4, dims, 8);
    memcpy(t + 12, &crc, 4);
    check("trailer: a map made for this texture matches it", MatchesDiffuse(d, file, sizeof(file)), crc);
    DWORD other = crc ^ 1;
    memcpy(t + 12, &other, 4);
    check("trailer: one made for other art (another CRC) does not", !MatchesDiffuse(d, file, sizeof(file)), 0);
    memcpy(t + 16, &crc, 4);
    check("trailer: ...unless its _s twin's CRC matches", MatchesDiffuse(d, file, sizeof(file)), 0);
    WORD smaller[2] = { 32, 32 };
    memcpy(t + 4, smaller, 4);
    check("trailer: a map made for a smaller texture (an HD swap) does not", !MatchesDiffuse(d, file, sizeof(file)),
          0);
    memset(t, 0, 24);
    check("trailer: no trailer: trusted", MatchesDiffuse(d, file, sizeof(file)), 0);
    d->Release();
}

static void TestGenerate(CheckFn check)
{
    IDirect3DTexture9* map = Generate(g_dev, g_tStripes);
    check("generate: a map is made from the diffuse", map != NULL, 0);
    if (!map) return;
    D3DSURFACE_DESC d;
    map->GetLevelDesc(0, &d);
    D3DLOCKED_RECT lr;
    float rise = 0, fall = 0, gy = 0;
    if (SUCCEEDED(map->LockRect(0, &lr, NULL, D3DLOCK_READONLY))) {
        const BYTE* row = (const BYTE*)lr.pBits + 32 * lr.Pitch;
        rise = row[0 * 4 + 2] / 255.0f;      // texel 0: brightness rising toward +u
        fall = row[8 * 4 + 2] / 255.0f;      // texel 8: falling
        gy = row[4 * 4 + 1] / 255.0f;
        map->UnlockRect(0);
    }
    check("generate: rising brightness tilts the normal toward -u", rise < 0.45f, rise);
    check("generate: falling brightness tilts it toward +u", fall > 0.55f, fall);
    check("generate: no tilt along v", fabsf(gy - 0.5f) < 0.02f, gy);
    check("generate: full mip chain", map->GetLevelCount() == 7 && d.Width == 64, map->GetLevelCount());
    map->Release();
}

static void TestPatch(CheckFn check)
{
    ID3DBlob* b3 = Compile(kPsTexSrc, "ps_3_0");
    ID3DBlob* b2 = Compile(kPsTexSrc, "ps_2_0");
    ID3DBlob* bf = Compile(kPsFlatSrc, "ps_3_0");
    if (!b3 || !b2 || !bf) {
        check("patch: test shaders compile (d3dcompiler_47)", false, 0);
        return;
    }
    PsScan s;
    bool scan3 = ScanPs((const DWORD*)b3->GetBufferPointer(), (UINT)b3->GetBufferSize() / 4, s);
    DWORD layers = 0;
    UINT n = BuildPs((const DWORD*)b3->GetBufferPointer(), s, true, g_outBuf, sizeof(g_outBuf) / 4, &layers);
    check("patch: ps_3_0 world shader scanned, its texld s0 off an input followed", scan3 && layers == 1,
          (double)layers);
    IDirect3DPixelShader9* ps = NULL;
    check("patch: its full variant is a valid shader", n && SUCCEEDED(g_dev->CreatePixelShader(g_outBuf, &ps)), n);
    if (ps) ps->Release(), ps = NULL;
    n = BuildPs((const DWORD*)b3->GetBufferPointer(), s, false, g_outBuf, sizeof(g_outBuf) / 4);
    check("patch: its zero variant is a valid shader", n && SUCCEEDED(g_dev->CreatePixelShader(g_outBuf, &ps)), n);
    if (ps) ps->Release(), ps = NULL;

    bool scan2 = ScanPs((const DWORD*)b2->GetBufferPointer(), (UINT)b2->GetBufferSize() / 4, s);
    UINT nf = BuildPs((const DWORD*)b2->GetBufferPointer(), s, true, g_outBuf, sizeof(g_outBuf) / 4);
    n = BuildPs((const DWORD*)b2->GetBufferPointer(), s, false, g_outBuf, sizeof(g_outBuf) / 4);
    check("patch: ps_2_0: no full variant, a valid zero variant",
          scan2 && !nf && n && SUCCEEDED(g_dev->CreatePixelShader(g_outBuf, &ps)), n);
    if (ps) ps->Release(), ps = NULL;

    bool scanf = ScanPs((const DWORD*)bf->GetBufferPointer(), (UINT)bf->GetBufferSize() / 4, s);
    nf = BuildPs((const DWORD*)bf->GetBufferPointer(), s, true, g_outBuf, sizeof(g_outBuf) / 4);
    check("patch: a shader without a texture: no full variant", scanf && !nf, nf);

    g_dev->CreatePixelShader((const DWORD*)b3->GetBufferPointer(), &g_tPsTex);
    g_dev->CreatePixelShader((const DWORD*)bf->GetBufferPointer(), &g_tPsFlat);
    b3->Release(); b2->Release(); bf->Release();
}

// --------------------------------------------------------------- for the draw part
struct TVtx { float x, y, z, w, u, v; };

// A frame starts (what our Present hook does).
void NM_NewFrame()
{
    g_newFrame = true; g_afterWorld = false; g_gbClear = false; g_budget = g_set.perFrame;
}

// The wall over rows H/4..H at depth zb, in grey `grey`, with the stripes texture
// (textured = true) or the flat shader, through the draw hooks' path.
bool NM_DrawWall(IDirect3DDevice9* dev, IDirect3DSurface9* rt, IDirect3DSurface9* ds, UINT W, UINT H, float zb,
                 float grey, bool textured)
{
    dev->SetRenderTarget(0, rt);
    dev->SetDepthStencilSurface(ds);
    D3DVIEWPORT9 vp = { 0, 0, W, H, 0, 1 };
    dev->SetViewport(&vp);
    dev->SetVertexDeclaration(g_tDecl);
    dev->SetVertexShader(g_tVs);
    dev->SetPixelShader(textured ? g_tPsTex : g_tPsFlat);
    dev->SetTexture(0, g_tStripes);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    float c[4] = { grey, grey, grey, 1 };
    dev->SetPixelShaderConstantF(0, c, 1);
    float top = 1.0f - 2.0f * 0.25f;
    TVtx q[4] = { { -1, top, zb, 1, 0, 0 }, { 1, top, zb, 1, 1, 0 }, { -1, -1, zb, 1, 0, 1 }, { 1, -1, zb, 1, 1, 1 } };
    dev->BeginScene();
    bool hooked = NormalMaps_BeforeDraw(dev);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(TVtx));
    if (hooked) NormalMaps_AfterDraw(dev);
    dev->EndScene();
    return hooked;
}

// The wall with the two-layer shader: stage 0 the stripes, stage 1 the stripes
// mirrored, blended by `weight` (stage 2, unnamed).
bool NM_DrawLayered(IDirect3DDevice9* dev, IDirect3DSurface9* rt, IDirect3DSurface9* ds, UINT W, UINT H, float zb,
                    float weight)
{
    D3DLOCKED_RECT lr;
    g_tWeight->LockRect(0, &lr, NULL, 0);
    int w = (int)(weight * 255.0f + 0.5f);
    *(DWORD*)lr.pBits = D3DCOLOR_ARGB(255, w, w, w);
    g_tWeight->UnlockRect(0);
    dev->SetRenderTarget(0, rt);
    dev->SetDepthStencilSurface(ds);
    D3DVIEWPORT9 vp = { 0, 0, W, H, 0, 1 };
    dev->SetViewport(&vp);
    dev->SetVertexDeclaration(g_tDecl);
    dev->SetVertexShader(g_tVsLayer);
    dev->SetPixelShader(g_tPsLayer);
    for (DWORD st = 0; st < 3; ++st) {
        dev->SetTexture(st, st < 2 ? (IDirect3DBaseTexture9*)g_tStripes : g_tWeight);
        dev->SetSamplerState(st, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        dev->SetSamplerState(st, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        dev->SetSamplerState(st, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    }
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    float c[4] = { 1, 1, 1, 1 };
    dev->SetPixelShaderConstantF(0, c, 1);
    float top = 1.0f - 2.0f * 0.25f;
    TVtx q[4] = { { -1, top, zb, 1, 0, 0 }, { 1, top, zb, 1, 1, 0 }, { -1, -1, zb, 1, 0, 1 }, { 1, -1, zb, 1, 1, 1 } };
    dev->BeginScene();
    bool hooked = NormalMaps_BeforeDraw(dev);
    IDirect3DPixelShader9* bound = NULL;
    dev->GetPixelShader(&bound);
    bool full = false;
    PsEntry* e = PatchedFor(dev, g_tPsLayer);
    if (e) full = bound == e->full && e->layers == 7;
    if (bound) bound->Release();
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(TVtx));
    if (hooked) NormalMaps_AfterDraw(dev);
    dev->EndScene();
    for (DWORD st = 1; st < 3; ++st) dev->SetTexture(st, NULL);
    return hooked && full;
}

void NM_ReadGbuf(IDirect3DDevice9* dev, UINT x, UINT y, float out[4])
{
    out[0] = out[1] = out[2] = out[3] = -1;
    if (!g_gbSurf) return;
    D3DSURFACE_DESC d;
    g_gbSurf->GetDesc(&d);
    IDirect3DSurface9* sys = NULL;
    dev->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &sys, NULL);
    dev->GetRenderTargetData(g_gbSurf, sys);
    D3DLOCKED_RECT lr;
    if (SUCCEEDED(sys->LockRect(&lr, NULL, D3DLOCK_READONLY))) {
        const BYTE* p = (const BYTE*)lr.pBits + y * lr.Pitch + x * 4;
        out[0] = p[2] / 255.0f; out[1] = p[1] / 255.0f; out[2] = p[0] / 255.0f; out[3] = p[3] / 255.0f;
        sys->UnlockRect();
    }
    sys->Release();
}

// The device state after a hooked draw: RT1 off, the game's shader, s7 empty.
bool NM_StateBack(IDirect3DDevice9* dev)
{
    IDirect3DSurface9* rt1 = NULL;
    dev->GetRenderTarget(1, &rt1);
    IDirect3DPixelShader9* ps = NULL;
    dev->GetPixelShader(&ps);
    IDirect3DBaseTexture9* t7 = NULL;
    dev->GetTexture(kMapStage, &t7);
    bool ok = !rt1 && ps == g_tPsTex && !t7;
    if (rt1) rt1->Release();
    if (ps) ps->Release();
    if (t7) t7->Release();
    return ok;
}

// The unit tests, then everything ready for NM_DrawWall. False: no MRT / ps_3_0 here.
bool NM_Setup(IDirect3DDevice9* dev, CheckFn check)
{
    strcpy_s(g_dir, sizeof(g_dir), ".\\");
    HMODULE dc = LoadLibraryA("d3dcompiler_47.dll");
    g_compile = dc ? (D3DCompile_t)GetProcAddress(dc, "D3DCompile") : NULL;
    NormalMapSettings set = { true, true, true, 1.5f, 6.0f, 4, 512 };
    NormalMaps_Configure(set);
    if (!UseDevice(dev)) {
        check("device: two render targets and ps_3_0", false, 0);
        return false;
    }
    dev->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_tStripes, NULL);
    D3DLOCKED_RECT lr;
    g_tStripes->LockRect(0, &lr, NULL, 0);
    for (UINT y = 0; y < 64; ++y)
        for (UINT x = 0; x < 64; ++x) {
            int g = (int)(StripeU((x + 0.5f) / 64.0f) * 255.0f + 0.5f);
            ((DWORD*)((BYTE*)lr.pBits + y * lr.Pitch))[x] = D3DCOLOR_XRGB(g, g, g);
        }
    g_tStripes->UnlockRect(0);
    static const D3DVERTEXELEMENT9 el[] = {
        { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
        { 0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
        D3DDECL_END()
    };
    dev->CreateVertexDeclaration(el, &g_tDecl);
    ID3DBlob* vs = Compile(kVsSrc, "vs_3_0");
    if (vs) { dev->CreateVertexShader((const DWORD*)vs->GetBufferPointer(), &g_tVs); vs->Release(); }
    vs = Compile(kVsLayerSrc, "vs_3_0");
    if (vs) { dev->CreateVertexShader((const DWORD*)vs->GetBufferPointer(), &g_tVsLayer); vs->Release(); }
    ID3DBlob* pl = Compile(kPsLayerSrc, "ps_3_0");
    if (pl) { dev->CreatePixelShader((const DWORD*)pl->GetBufferPointer(), &g_tPsLayer); pl->Release(); }
    dev->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_tWeight, NULL);

    TestNames(check);
    TestBlp(check);
    TestTrailer(check);
    TestGenerate(check);
    // the generated map hangs on the stripes now? (MapFor makes it on the first draw)
    TestPatch(check);
    return g_tVs && g_tPsTex && g_tPsFlat && g_tVsLayer && g_tPsLayer && g_tWeight;
}

void NM_Release()
{
    RELEASE(g_tVs); RELEASE(g_tPsTex); RELEASE(g_tPsFlat); RELEASE(g_tStripes); RELEASE(g_tDecl);
    RELEASE(g_tVsLayer); RELEASE(g_tPsLayer); RELEASE(g_tWeight);
}

bool NM_GBufferReleased() { return g_gbTex == NULL && g_scratch == NULL; }
