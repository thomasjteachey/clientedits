// atmosphere_offline_test.cpp - runs atmosphere.cpp's real patcher, shaders and
// passes on a real Direct3D 9 device (hidden window), no game needed.
//
// Checks:
//   patch    every permutation of the game's particle shaders (vs_2_0 / vs_3_0
//            CDiffuse_T1 + Color_T1, ps_2_0 / ps_3_0 Combiners_Mod; copied out of
//            the client's MPQs by atmosphere_fixtures.py) patches, and the
//            runtime accepts every patched shader.
//   soft     the game's own Color_T1 #0 + Combiners_Mod #0 (shader model 3 and
//            2) draw a white "particle" at view z 0.5 over a depth copy holding
//            1.0 (left) and 0.75 (right), SoftRange 1: additive and alpha blends
//            come out at the fade (0.5 / 0.25), modulate fades toward white;
//            outside a particle pass, or with soft particles off, nothing changes.
//   models   every shader model 3 M2 model pixel shader (27 Combiners_* files)
//            patches with the fog tail, every model vertex shader with the
//            clip position, and the runtime accepts them.
//   fog      a see-through draw in the transparent passes takes the haze for
//            its own distance: alpha / premultiplied / solid mix toward the
//            fog colour, additive only dims, modulate eases toward neutral;
//            the sky's haze and the shafts' light likewise; nothing with
//            FogTransparent off, outside those passes, or without this
//            frame's constants; a particle there is softened and fogged.
//   restore  after the draw the game's shaders, the pixel constants, the
//            texture and sampler states we borrowed are back.
//   depth    the depth copy holds the view z the INTZ depth stands for, and
//            "nothing drawn" for the cleared (sky) part.
//   fog      ground below the camera gets fogged, ground level with the camera
//            far less, the sky not at all; the colour is the game's fog colour.
//   mist     ground at the player's feet 20 yd ahead gets the ground mist (more
//            at a higher strength), the sky above none; nothing with it off,
//            indoors, while flying, or with the player far away; a jump keeps
//            the layer on the ground, a fall takes it down.
//
// Build + run: scripts\atmosphere_offline_test.bat
#include "../src/atmosphere.cpp"
void FrameCheck_Enter(IDirect3DDevice9*, int, bool) {}       // framecheck.inl (in lighting.cpp)
void FrameCheck_Leave(IDirect3DDevice9*, int) {}
#include <vector>
#pragma comment(lib, "d3d9.lib")
#pragma comment(lib, "user32.lib")

static const UINT W = 128, H = 64;
static int g_failures = 0;

// lighting.cpp's side of the volume pass, stood in (the test fills g_testVol)
static LightingVolume g_testVol;
bool Lighting_TakeVolume(LightingVolume& out) { out = g_testVol; return true; }
// sky.cpp's side of the haze, stood in (none: the fog test sets the tail's constants itself)
bool Sky_HazeConstants(float out[19][4]) { (void)out; return false; }

static void Check(const char* what, bool ok, double v)
{
    printf("  [%s] %-66s v=%.3f\n", ok ? "PASS" : "FAIL", what, v);
    if (!ok) ++g_failures;
}

// ------------------------------------------------------------ .bls permutations
static std::vector<std::vector<DWORD>> LoadBls(const char* path)
{
    std::vector<std::vector<DWORD>> out;
    FILE* f = NULL;
    if (fopen_s(&f, path, "rb") || !f) return out;
    std::vector<BYTE> b;
    BYTE buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) b.insert(b.end(), buf, buf + n);
    fclose(f);
    for (size_t i = 4; i + 4 <= b.size(); i += 4) {
        DWORD t = *(DWORD*)&b[i];
        if (t != 0xFFFE0200 && t != 0xFFFE0300 && t != 0xFFFF0200 && t != 0xFFFF0300) continue;
        DWORD size = *(DWORD*)&b[i - 4];
        if (size < 8 || size % 4 || i + size > b.size()) continue;
        if (*(DWORD*)&b[i + size - 4] != 0x0000FFFF) continue;
        out.push_back(std::vector<DWORD>((DWORD*)&b[i], (DWORD*)&b[i + size]));
        i += size - 4;
    }
    return out;
}

static void PatchAll(IDirect3DDevice9* dev, const char* dir)
{
    const char* files[] = { "vs_2_0_CDiffuse_T1.bls", "vs_2_0_Color_T1.bls", "vs_3_0_CDiffuse_T1.bls",
                            "vs_3_0_Color_T1.bls", "ps_2_0_Combiners_Mod.bls", "ps_3_0_Combiners_Mod.bls" };
    for (const char* name : files) {
        char path[MAX_PATH];
        _snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\%s", dir, name);
        auto perms = LoadBls(path);
        bool vertex = name[0] == 'v';
        int patched = 0, created = 0, origOk = 0;
        for (auto& code : perms) {
            UINT words = 0;
            PsPatch p;
            bool ok = vertex ? PatchVs(code.data(), (UINT)code.size(), g_outBuf, sizeof(g_outBuf) / 4, words)
                             : PatchPs(code.data(), (UINT)code.size(), g_outBuf, sizeof(g_outBuf) / 4, words, p);
            IUnknown* o = NULL;
            bool oo = vertex ? SUCCEEDED(dev->CreateVertexShader(code.data(), (IDirect3DVertexShader9**)&o))
                             : SUCCEEDED(dev->CreatePixelShader(code.data(), (IDirect3DPixelShader9**)&o));
            if (o) o->Release();
            if (oo) ++origOk;
            if (!ok) continue;
            ++patched;
            IUnknown* s = NULL;
            bool made = vertex ? SUCCEEDED(dev->CreateVertexShader(g_outBuf, (IDirect3DVertexShader9**)&s))
                               : SUCCEEDED(dev->CreatePixelShader(g_outBuf, (IDirect3DPixelShader9**)&s));
            if (s) s->Release();
            if (made) ++created;
        }
        char what[160];
        _snprintf_s(what, sizeof(what), _TRUNCATE, "patch %s: %d of %d patched, %d created (originals %d)", name,
                    patched, (int)perms.size(), created, origOk);
        Check(what, !perms.empty() && patched == (int)perms.size() && created == origOk, patched);
    }
}

// ------------------------------------------------------------ soft particles
struct PVtx { float x, y, z; DWORD c; float u, v; };

static float ReadPixel(IDirect3DDevice9* dev, IDirect3DSurface9* rt, UINT x, UINT y, int ch = 2)
{
    D3DSURFACE_DESC d;
    rt->GetDesc(&d);
    IDirect3DSurface9* sys = NULL;
    dev->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &sys, NULL);
    dev->GetRenderTargetData(rt, sys);
    D3DLOCKED_RECT lr;
    float v = -1;
    if (SUCCEEDED(sys->LockRect(&lr, NULL, D3DLOCK_READONLY))) {
        BYTE* row = (BYTE*)lr.pBits + y * lr.Pitch;
        if (d.Format == D3DFMT_R32F) v = ((float*)row)[x];
        else v = row[x * 4 + ch] / 255.0f;   // B G R A
        sys->UnlockRect();
    }
    sys->Release();
    return v;
}

static IDirect3DVertexShader9* MakeVs(IDirect3DDevice9* dev, const char* path)
{
    auto perms = LoadBls(path);
    IDirect3DVertexShader9* s = NULL;
    if (!perms.empty()) dev->CreateVertexShader(perms[0].data(), &s);
    return s;
}
static IDirect3DPixelShader9* MakePs(IDirect3DDevice9* dev, const char* path)
{
    auto perms = LoadBls(path);
    IDirect3DPixelShader9* s = NULL;
    if (!perms.empty()) dev->CreatePixelShader(perms[0].data(), &s);
    return s;
}

// One particle draw the way the game makes it: its shaders and constants set,
// through the hook pair lighting.cpp calls.
static void DrawParticle(IDirect3DDevice9* dev, IDirect3DVertexShader9* vs, IDirect3DPixelShader9* ps,
                         IDirect3DVertexDeclaration9* decl, IDirect3DTexture9* white, DWORD src, DWORD dst,
                         DWORD color, bool viaHooks, bool* restored)
{
    float c[34][4] = {};
    c[0][0] = 1;
    c[2][0] = 1; c[3][1] = 1; c[4][2] = 0.5f; c[5][2] = 1;    // clip = (x, y, z/2, z)
    c[6][0] = 1; c[7][1] = 1;                                  // texcoords as given
    c[30][0] = 0; c[30][1] = 1; c[30][2] = 1;                  // fog factor 1 (none)
    c[31][0] = 1; c[32][1] = 1; c[33][2] = 1;                  // view = world
    dev->SetVertexShaderConstantF(0, c[0], 34);
    float pc[3][4] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 } };   // ps c2: fog colour
    dev->SetPixelShaderConstantF(0, pc[0], 3);
    dev->SetVertexDeclaration(decl);
    dev->SetVertexShader(vs);
    dev->SetPixelShader(ps);
    dev->SetTexture(0, white);
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, src);
    dev->SetRenderState(D3DRS_DESTBLEND, dst);
    // sentinel values where the fade will borrow a sampler / constants
    float sentinel[4] = { 7, 8, 9, 10 };
    for (int i = 0; i < 224; ++i) dev->SetPixelShaderConstantF(i, sentinel, 1);
    dev->SetPixelShaderConstantF(0, pc[0], 3);
    dev->SetSamplerState(15, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetTexture(15, white);
    const float z = 0.5f;
    PVtx v[4] = {
        { -z, -z, z, color, 0, 0 }, { -z, z, z, color, 0, 0 }, { z, -z, z, color, 0, 0 }, { z, z, z, color, 0, 0 },
    };
    if (viaHooks) {
        bool soft = Atmosphere_BeforeDraw(dev);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(PVtx));
        if (soft) Atmosphere_AfterDraw(dev);
    } else {
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(PVtx));
    }
    if (restored) {
        IDirect3DVertexShader9* cvs = NULL; IDirect3DPixelShader9* cps = NULL; IDirect3DBaseTexture9* t15 = NULL;
        dev->GetVertexShader(&cvs); dev->GetPixelShader(&cps); dev->GetTexture(15, &t15);
        DWORD mag = 0;
        dev->GetSamplerState(15, D3DSAMP_MAGFILTER, &mag);
        bool constsOk = true;
        for (int i = 3; i < 224; ++i) {
            float f[4];
            dev->GetPixelShaderConstantF(i, f, 1);
            if (memcmp(f, sentinel, 16)) constsOk = false;
        }
        *restored = cvs == vs && cps == ps && t15 == white && mag == D3DTEXF_LINEAR && constsOk;
        if (cvs) cvs->Release(); if (cps) cps->Release(); if (t15) t15->Release();
    }
    dev->SetTexture(15, NULL);
}

static void SoftTests(IDirect3DDevice9* dev, const char* dir, int sm)
{
    char p[MAX_PATH];
    _snprintf_s(p, sizeof(p), _TRUNCATE, "%s\\vs_%d_0_Color_T1.bls", dir, sm);
    IDirect3DVertexShader9* vs = MakeVs(dev, p);
    _snprintf_s(p, sizeof(p), _TRUNCATE, "%s\\ps_%d_0_Combiners_Mod.bls", dir, sm);
    IDirect3DPixelShader9* ps = MakePs(dev, p);
    if (!vs || !ps) { Check("load the game's particle shaders", false, sm); return; }
    static const D3DVERTEXELEMENT9 el[] = {
        { 0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
        { 0, 12, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0 },
        { 0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
        D3DDECL_END()
    };
    IDirect3DVertexDeclaration9* decl = NULL;
    dev->CreateVertexDeclaration(el, &decl);
    IDirect3DTexture9* white = NULL;
    dev->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &white, NULL);
    D3DLOCKED_RECT lr;
    white->LockRect(0, &lr, NULL, 0); *(DWORD*)lr.pBits = 0xFFFFFFFF; white->UnlockRect(0);
    IDirect3DTexture9* rtTex = NULL; IDirect3DSurface9* rt = NULL;
    dev->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtTex, NULL);
    rtTex->GetSurfaceLevel(0, &rt);

    // the depth copy: 1.0 on the left, 0.75 on the right
    g_failed = false;
    EnsureObjects(dev, W, H);
    dev->SetRenderTarget(0, g_zSurf);
    D3DRECT left = { 0, 0, (LONG)W / 2, (LONG)H }, right = { (LONG)W / 2, 0, (LONG)W, (LONG)H };
    dev->Clear(1, &left, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 255, 255, 255), 1, 0);
    dev->Clear(1, &right, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 191, 191, 191), 1, 0);
    float zl = ReadPixel(dev, g_zSurf, 10, 10), zr = ReadPixel(dev, g_zSurf, W - 10, 10);
    g_zValid = true; g_zFrame = g_frame; g_active = true; g_soft = 1; g_partOk = true; g_softRange = 1.0f;
    float fl = (zl - 0.5f) / 1.0f, fr = (zr - 0.5f) / 1.0f;
    dev->SetRenderTarget(0, rt);
    D3DVIEWPORT9 vp = { 0, 0, W, H, 0, 1 };
    dev->SetViewport(&vp);
    dev->BeginScene();
    char what[160];

    struct Case { const char* name; DWORD src, dst, color, clear; float wantL, wantR; } cases[] = {
        { "additive", D3DBLEND_ONE, D3DBLEND_ONE, 0xFFFFFFFF, 0xFF000000, fl, fr },
        { "alpha", D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, 0xFFFFFFFF, 0xFF000000, fl, fr },
        { "modulate", D3DBLEND_DESTCOLOR, D3DBLEND_ZERO, 0xFF000000, 0xFF808080,
          0.502f * (1 - fl), 0.502f * (1 - fr) },
        { "modulate 2x", D3DBLEND_DESTCOLOR, D3DBLEND_SRCCOLOR, 0xFF000000, 0xFF808080,
          0.502f * (1 - fl), 0.502f * (1 - fr) },
    };
    for (auto& cs : cases) {
        dev->Clear(0, NULL, D3DCLEAR_TARGET, cs.clear, 1, 0);
        g_inParticles = 1;
        bool restored = false;
        unsigned before = g_spSoft;
        DrawParticle(dev, vs, ps, decl, white, cs.src, cs.dst, cs.color, true, &restored);
        g_inParticles = 0;
        float l = ReadPixel(dev, rt, W / 4, H / 2), r = ReadPixel(dev, rt, 3 * W / 4, H / 2);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "sm%d %s: left fades to %.3f (got %.3f), right to %.3f", sm,
                    cs.name, cs.wantL, l, cs.wantR);
        Check(what, g_spSoft == before + 1 && fabsf(l - cs.wantL) < 0.03f && fabsf(r - cs.wantR) < 0.03f, r);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "sm%d %s: shaders, constants, sampler 15 put back", sm, cs.name);
        Check(what, restored, restored);
    }
    // outside a particle pass: untouched
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFF000000, 1, 0);
    g_inParticles = 0;
    DrawParticle(dev, vs, ps, decl, white, D3DBLEND_ONE, D3DBLEND_ONE, 0xFFFFFFFF, true, NULL);
    float l = ReadPixel(dev, rt, W / 4, H / 2);
    _snprintf_s(what, sizeof(what), _TRUNCATE, "sm%d outside a particle pass: full brightness", sm);
    Check(what, l > 0.98f, l);
    // soft particles off: untouched
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFF000000, 1, 0);
    g_inParticles = 1; g_soft = 0;
    DrawParticle(dev, vs, ps, decl, white, D3DBLEND_ONE, D3DBLEND_ONE, 0xFFFFFFFF, true, NULL);
    g_inParticles = 0; g_soft = 1;
    l = ReadPixel(dev, rt, W / 4, H / 2);
    _snprintf_s(what, sizeof(what), _TRUNCATE, "sm%d soft particles off: full brightness", sm);
    Check(what, l > 0.98f, l);
    // a stale depth copy (last frame's): untouched
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFF000000, 1, 0);
    g_inParticles = 1; ++g_frame;
    DrawParticle(dev, vs, ps, decl, white, D3DBLEND_ONE, D3DBLEND_ONE, 0xFFFFFFFF, true, NULL);
    g_inParticles = 0; g_zFrame = g_frame;
    l = ReadPixel(dev, rt, W / 4, H / 2);
    _snprintf_s(what, sizeof(what), _TRUNCATE, "sm%d no depth copy this frame: full brightness", sm);
    Check(what, l > 0.98f, l);
    dev->EndScene();

    rt->Release(); rtTex->Release(); white->Release(); decl->Release();
    vs->Release(); ps->Release();
}

// ------------------------------------------------------------ fog on transparent draws
// Every shader model 3 M2 model / particle pixel shader patches with the fog
// tail (and Combiners_Mod with soft particles + fog), every model vertex shader
// with the clip position, and the runtime accepts them all.
static void PatchModels(IDirect3DDevice9* dev, const char* dir)
{
    Check("the fog tail shader reads", g_tail.ok, g_tail.maxTemp);
    const char* ps[] = { "Opaque", "Mod", "Mod2x", "Add", "Fade", "Opaque_Opaque", "Opaque_Mod", "Opaque_Mod2x",
                         "Opaque_Add", "Opaque_AddNA", "Opaque_Mod2xNA", "Opaque_AddAlpha", "Mod_Opaque", "Mod_Mod",
                         "Mod_Mod2x", "Mod_Add", "Mod_AddNA", "Mod_Mod2xNA", "Mod2x_Opaque", "Mod2x_Mod2x",
                         "Mod2x_Add", "Add_Opaque", "Add_Mod", "Add_Mod2x", "Add_Add", "Opaque_Mod2xNA_Alpha",
                         "Opaque_AddAlpha_Alpha" };
    int files = 0, perms = 0, patched = 0, created = 0, origOk = 0;
    for (const char* n : ps) {
        char path[MAX_PATH];
        _snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\ps_3_0_Combiners_%s.bls", dir, n);
        auto all = LoadBls(path);
        if (all.empty()) continue;
        ++files;
        for (int mode = 0; mode < 2; ++mode) {
            if (mode == 1 && strcmp(n, "Mod")) continue;        // soft + fog: the particle shader
            for (auto& code : all) {
                ++perms;
                IDirect3DPixelShader9* o = NULL;
                if (SUCCEEDED(dev->CreatePixelShader(code.data(), &o))) ++origOk;
                if (o) o->Release();
                UINT words = 0;
                PsPatch p;
                if (!PatchPs(code.data(), (UINT)code.size(), g_outBuf, sizeof(g_outBuf) / 4, words, p, mode == 1,
                             true))
                    continue;
                ++patched;
                IDirect3DPixelShader9* s = NULL;
                if (SUCCEEDED(dev->CreatePixelShader(g_outBuf, &s))) ++created;
                if (s) s->Release();
            }
        }
    }
    char what[160];
    _snprintf_s(what, sizeof(what), _TRUNCATE, "fog patch: %d model pixel shader files, %d of %d patched, %d created",
                files, patched, perms, created);
    Check(what, files == 27 && patched == perms && created == origOk, patched);
    const char* vs[] = { "Diffuse_T1", "Diffuse_T2", "Diffuse_Env", "Diffuse_T1_T2", "Diffuse_T1_Env",
                         "Diffuse_Env_T2", "Diffuse_Env_Env" };
    files = perms = patched = created = origOk = 0;
    for (const char* n : vs) {
        char path[MAX_PATH];
        _snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\vs_3_0_%s.bls", dir, n);
        auto all = LoadBls(path);
        if (all.empty()) continue;
        ++files;
        for (auto& code : all) {
            ++perms;
            IDirect3DVertexShader9* o = NULL;
            if (SUCCEEDED(dev->CreateVertexShader(code.data(), &o))) ++origOk;
            if (o) o->Release();
            UINT words = 0;
            if (!PatchVs(code.data(), (UINT)code.size(), g_outBuf, sizeof(g_outBuf) / 4, words)) continue;
            ++patched;
            IDirect3DVertexShader9* s = NULL;
            if (SUCCEEDED(dev->CreateVertexShader(g_outBuf, &s))) ++created;
            if (s) s->Release();
        }
    }
    _snprintf_s(what, sizeof(what), _TRUNCATE, "clip patch: %d model vertex shader files, %d of %d patched, %d created",
                files, patched, perms, created);
    Check(what, files == 7 && patched == perms && created == origOk, patched);
}

// The share of the colour left at pixel (px, py) of the test quad (view z 0.5,
// projection p0 = p5 = 1) under uniform fog of density d per yard from 0 yd.
static float FogT(UINT px, UINT py, float d)
{
    float nx = (px + 0.5f) / W * 2 - 1, ny = 1 - (py + 0.5f) / H * 2;
    float z = 0.5f, dist = sqrtf(nx * z * nx * z + ny * z * ny * z + z * z);
    return expf(-d * dist);
}

static USHORT Half(float f)
{
    // positive normal numbers only (enough for the test texture)
    DWORD b = *(DWORD*)&f;
    int e = (int)((b >> 23) & 0xFF) - 127 + 15;
    return (USHORT)((e << 10) | ((b >> 13) & 0x3FF));
}

static void FogTests(IDirect3DDevice9* dev, const char* dir)
{
    char p[MAX_PATH];
    _snprintf_s(p, sizeof(p), _TRUNCATE, "%s\\vs_3_0_Color_T1.bls", dir);
    IDirect3DVertexShader9* vs = MakeVs(dev, p);
    _snprintf_s(p, sizeof(p), _TRUNCATE, "%s\\ps_3_0_Combiners_Mod.bls", dir);
    IDirect3DPixelShader9* ps = MakePs(dev, p);
    if (!vs || !ps) { Check("load the game's particle shaders", false, 3); return; }
    static const D3DVERTEXELEMENT9 el[] = {
        { 0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
        { 0, 12, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0 },
        { 0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
        D3DDECL_END()
    };
    IDirect3DVertexDeclaration9* decl = NULL;
    dev->CreateVertexDeclaration(el, &decl);
    IDirect3DTexture9* white = NULL;
    dev->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &white, NULL);
    D3DLOCKED_RECT lr;
    white->LockRect(0, &lr, NULL, 0); *(DWORD*)lr.pBits = 0xFFFFFFFF; white->UnlockRect(0);
    IDirect3DTexture9* rtTex = NULL; IDirect3DSurface9* rt = NULL;
    dev->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtTex, NULL);
    rtTex->GetSurfaceLevel(0, &rt);
    // a stand-in shaft texture: light 0.5, scene 100 yd behind
    IDirect3DTexture9* vol = NULL;
    dev->CreateTexture(1, 1, 1, 0, D3DFMT_A16B16G16R16F, D3DPOOL_MANAGED, &vol, NULL);
    if (vol && SUCCEEDED(vol->LockRect(0, &lr, NULL, 0))) {
        USHORT* h = (USHORT*)lr.pBits;
        h[0] = h[1] = h[2] = Half(0.5f); h[3] = Half(100.0f);
        vol->UnlockRect(0);
    }

    g_failed = false; g_active = true; g_transOk = true; g_fogTrans = 1; g_partOk = true;
    g_zW = W; g_zH = H;
    dev->SetRenderTarget(0, rt);
    D3DVIEWPORT9 vp = { 0, 0, W, H, 0, 1 };
    dev->SetViewport(&vp);
    dev->BeginScene();
    char what[200];
    const UINT cx = W / 2, cy = H / 2;
    const float d = 2.0f;
    float T = FogT(cx, cy, d);

    auto Reset = [&]() {
        memset(g_tailC, 0, sizeof(g_tailC));
        g_tailC[0][0] = 1; g_tailC[0][1] = 1;                     // projection
        g_tailC[1][2] = 1;                                         // world z = view z (no matter: falloff 0)
        g_tailC[4][0] = 1; g_tailC[5][1] = 1; g_tailC[6][2] = 1;   // view = world
        g_tailC[18][1] = 150;
        g_tailFrame = g_frame;
    };
    auto Fog = [&](float r, float g, float b) {
        g_tailC[2][0] = d; g_tailC[2][1] = 0; g_tailC[2][2] = 0; g_tailC[2][3] = 1;
        g_tailC[3][0] = r; g_tailC[3][1] = g; g_tailC[3][2] = b; g_tailC[3][3] = 1;
    };
    auto Draw = [&](DWORD src, DWORD dst, DWORD color, DWORD clear, bool* restored) {
        dev->Clear(0, NULL, D3DCLEAR_TARGET, clear, 1, 0);
        g_inTransparent = 1;
        DrawParticle(dev, vs, ps, decl, white, src, dst, color, true, restored);
        g_inTransparent = 0;
    };
    struct Case { const char* name; DWORD src, dst, color, clear; float fr, fg, fb; int ch; float want; } cases[] = {
        { "alpha, black fog: white dims to the fog's share", D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, 0xFFFFFFFF,
          0xFF000000, 0, 0, 0, 2, T },
        { "alpha, red fog: red stays full", D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, 0xFFFFFFFF, 0xFF000000,
          1, 0, 0, 2, 1.0f },
        { "alpha, red fog: green dims", D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, 0xFFFFFFFF, 0xFF000000,
          1, 0, 0, 1, T },
        { "additive, red fog: the fog adds nothing", D3DBLEND_ONE, D3DBLEND_ONE, 0xFFFFFFFF, 0xFF000000,
          1, 0, 0, 2, T },
        { "premultiplied, red fog: red stays full", D3DBLEND_ONE, D3DBLEND_INVSRCALPHA, 0xFFFFFFFF, 0xFF000000,
          1, 0, 0, 2, 1.0f },
        { "modulate: a black particle darkens grey less", D3DBLEND_DESTCOLOR, D3DBLEND_ZERO, 0xFF000000,
          0xFF808080, 0, 0, 0, 2, 0.502f * (1 - T) },
        { "solid (ONE, ZERO), red fog: green dims", D3DBLEND_ONE, D3DBLEND_ZERO, 0xFFFFFFFF, 0xFF000000,
          1, 0, 0, 1, T },
    };
    for (auto& cs : cases) {
        Reset();
        Fog(cs.fr, cs.fg, cs.fb);
        bool restored = false;
        unsigned before = g_ftFogged;
        Draw(cs.src, cs.dst, cs.color, cs.clear, &restored);
        float v = ReadPixel(dev, rt, cx, cy, cs.ch);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "fog %s: %.3f (got %.3f)", cs.name, cs.want, v);
        Check(what, g_ftFogged == before + 1 && fabsf(v - cs.want) < 0.03f, v);
        _snprintf_s(what, sizeof(what), _TRUNCATE, "fog %s: shaders, constants, sampler 15 put back", cs.name);
        Check(what, restored, restored);
    }
    // the sky's haze: green bands, max 1, 2 per yard
    Reset();
    for (int i = 9; i <= 14; ++i) { g_tailC[i][0] = 0; g_tailC[i][1] = 1; g_tailC[i][2] = 0; }
    g_tailC[11][3] = 1; g_tailC[12][3] = d;
    g_tailC[7][2] = 1;
    Draw(D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, 0xFFFFFFFF, 0xFF000000, NULL);
    float r = ReadPixel(dev, rt, cx, cy, 2), g = ReadPixel(dev, rt, cx, cy, 1);
    _snprintf_s(what, sizeof(what), _TRUNCATE, "sky haze: red dims to %.3f (got %.3f), green stays (%.3f)", T, r, g);
    Check(what, fabsf(r - T) < 0.03f && g > 0.97f, r);

    // the shafts: 0.5 light, half of the way to the 1 yd reach -> 0.25
    Reset();
    g_tailC[18][0] = 1; g_tailC[18][1] = 0.25f;               // reach clamps to 1 yd
    IDirect3DTexture9* keepVol = g_volTex;
    g_volTex = vol; g_volFrame = g_frame;
    Draw(D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, 0xFF000000, 0xFF000000, NULL);
    r = ReadPixel(dev, rt, cx, cy, 2);
    _snprintf_s(what, sizeof(what), _TRUNCATE, "shafts: a black see-through model gets the air's light 0.25 (got %.3f)",
                r);
    Check(what, fabsf(r - 0.25f) < 0.03f, r);
    Draw(D3DBLEND_ONE, D3DBLEND_ONE, 0xFFFFFFFF, 0xFF000000, NULL);
    r = ReadPixel(dev, rt, cx, cy, 2);
    _snprintf_s(what, sizeof(what), _TRUNCATE, "shafts: an additive one dims to 0.75 (got %.3f)", r);
    Check(what, fabsf(r - 0.75f) < 0.03f, r);
    g_volFrame = g_frame - 1;                                  // not drawn this frame: strength stands, no texture
    Draw(D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, 0xFF000000, 0xFF000000, NULL);
    r = ReadPixel(dev, rt, cx, cy, 2);
    Check("shafts: no shaft texture this frame, no light", r < 0.03f, r);
    g_volTex = keepVol;

    // off switches: untouched
    Reset(); Fog(0, 0, 0);
    g_fogTrans = 0;
    Draw(D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, 0xFFFFFFFF, 0xFF000000, NULL);
    r = ReadPixel(dev, rt, cx, cy, 2);
    Check("FogTransparent = 0: full brightness", r > 0.98f, r);
    g_fogTrans = 1;
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFF000000, 1, 0);
    DrawParticle(dev, vs, ps, decl, white, D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, 0xFFFFFFFF, true, NULL);
    r = ReadPixel(dev, rt, cx, cy, 2);
    Check("outside the transparent passes: full brightness", r > 0.98f, r);
    g_tailFrame = g_frame - 1;
    Draw(D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, 0xFFFFFFFF, 0xFF000000, NULL);
    r = ReadPixel(dev, rt, cx, cy, 2);
    Check("no constants this frame (the pass did not run): full brightness", r > 0.98f, r);

    // a particle in the transparent pass: soft fade AND fog (depth copy 1.0 / 0.75 from the soft test)
    Reset(); Fog(0, 0, 0);
    g_zValid = true; g_zFrame = g_frame; g_soft = 1; g_softRange = 1.0f;
    float zl = ReadPixel(dev, g_zSurf, 10, 10);
    float fl = (zl - 0.5f) / 1.0f;
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFF000000, 1, 0);
    g_inParticles = 1; g_inTransparent = 1;
    unsigned softBefore = g_spSoft;
    bool restored = false;
    DrawParticle(dev, vs, ps, decl, white, D3DBLEND_ONE, D3DBLEND_ONE, 0xFFFFFFFF, true, &restored);
    g_inParticles = 0; g_inTransparent = 0;
    float want = fl * FogT(W / 4, H / 2, d);
    float l = ReadPixel(dev, rt, W / 4, H / 2);
    _snprintf_s(what, sizeof(what), _TRUNCATE, "particle in the transparent pass: faded and fogged %.3f (got %.3f)",
                want, l);
    Check(what, g_spSoft == softBefore + 1 && fabsf(l - want) < 0.03f, l);
    Check("particle in the transparent pass: everything put back", restored, restored);
    dev->EndScene();

    if (vol) vol->Release();
    rt->Release(); rtTex->Release(); white->Release(); decl->Release();
    vs->Release(); ps->Release();
}

// ------------------------------------------------------------ depth copy + fog
struct QVtx { float x, y, z, rhw; };

static void DepthAndFog(IDirect3DDevice9* dev, IDirect3D9* d3d)
{
    IDirect3DTexture9* intz = NULL; IDirect3DSurface9* ds = NULL;
    if (FAILED(dev->CreateTexture(W, H, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &intz, NULL))) {
        Check("INTZ depth texture (needed for the pass)", false, 0);
        return;
    }
    intz->GetSurfaceLevel(0, &ds);
    IDirect3DTexture9* rtTex = NULL; IDirect3DSurface9* rt = NULL;
    dev->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtTex, NULL);
    rtTex->GetSurfaceLevel(0, &rt);
    dev->SetRenderTarget(0, rt);
    dev->SetDepthStencilSurface(ds);
    D3DVIEWPORT9 vp = { 0, 0, W, H, 0, 1 };
    dev->SetViewport(&vp);

    // a GL-style projection (rows): ndc.x = vx/vz * p0, z_ndc = p10 + p14 / vz
    const float n = 0.5f, f = 1000.0f;
    float proj[16] = {};
    proj[0] = 1.0f; proj[5] = 2.0f; proj[10] = (f + n) / (f - n); proj[11] = 1; proj[14] = -2 * f * n / (f - n);
    AtmosInputs in = {};
    in.vp = vp;
    memcpy(in.proj, proj, sizeof(proj));
    in.depthA = (1 + proj[10]) * 0.5f;
    in.depthB = proj[14] * 0.5f;
    in.farLimit = 1e5f;
    // camera looking along world +x (view z), world z up = view y
    in.worldZ[0] = 0; in.worldZ[1] = 1; in.worldZ[2] = 0;
    in.camZ = 100;
    in.fogColor = 0xFF4080C0;
    in.fogEnd = 800;
    in.outdoor = 1;

    // depth: top half cleared (sky); bottom-left quarter at view z 200 (the
    // ground far below the camera: view y = -150 there), bottom-right at view z 200 too
    auto win = [&](float vz) { return in.depthA + in.depthB / vz; };
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
    dev->SetVertexShader(NULL); dev->SetPixelShader(NULL);
    dev->SetFVF(D3DFVF_XYZRHW);
    dev->SetRenderState(D3DRS_ZENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->BeginScene();
    float zb = win(200.0f);
    QVtx q[4] = { { 0, H / 2.0f, zb, 1 }, { (float)W, H / 2.0f, zb, 1 }, { 0, (float)H, zb, 1 }, { (float)W, (float)H, zb, 1 } };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(QVtx));
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetRenderState(D3DRS_ZENABLE, TRUE);   // the game's state, to see it come back
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFF202020, 1.0f, 0);

    g_failed = false; g_fog = 1; g_fogDensity = 0.006f; g_fogFalloff = 20; g_fogStart = 20; g_fogMax = 0.6f;
    D3DSURFACE_DESC dd;
    ds->GetDesc(&dd);
    // base level with a pixel row's ground: the bottom row looks down 1/2 of its distance
    bool ok = RenderAtmosphere(dev, ds, intz, dd, rt, in, true, in.camZ - 6.0f);
    dev->EndScene();
    Check("pass objects made, pass ran", ok, ok);

    float zBottom = ReadPixel(dev, g_zSurf, W / 2, H - 2);
    float zSky = ReadPixel(dev, g_zSurf, W / 2, 2);
    Check("depth copy: ground holds view z 200", fabsf(zBottom - 200.0f) < 0.5f, zBottom);
    Check("depth copy: the sky holds 'nothing drawn'", zSky > 1e5f, zSky);

    // the bottom row is ~80 yd below the camera (view y = -vz / p5 * ndc.y), the
    // row just under the horizon about level with it
    float below = ReadPixel(dev, rt, W / 2, H - 2, 0), level = ReadPixel(dev, rt, W / 2, H / 2 + 1, 0);
    float sky = ReadPixel(dev, rt, W / 2, 2, 0);
    float base = 0x20 / 255.0f;
    Check("fog: the sky is untouched", fabsf(sky - base) < 0.01f, sky);
    Check("fog: ground level with the camera gets a little", level > base + 0.01f && level < base + 0.35f, level);
    Check("fog: ground far below gets much more", below > level + 0.05f, below);
    float redBelow = ReadPixel(dev, rt, W / 2, H - 2, 2);
    Check("fog: in the game's fog colour (blue rises more than red)", below > redBelow + 0.1f, redBelow);

    // the state block put the game's state back
    DWORD z = 0, blend = 1;
    dev->GetRenderState(D3DRS_ZENABLE, &z);
    dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    IDirect3DSurface9* curDs = NULL; IDirect3DSurface9* curRt = NULL;
    dev->GetDepthStencilSurface(&curDs); dev->GetRenderTarget(0, &curRt);
    Check("state: z test, blend, depth buffer and target back", z == TRUE && blend == FALSE && curDs == ds && curRt == rt, z);
    if (curDs) curDs->Release(); if (curRt) curRt->Release();

    // fog off: nothing drawn over the frame, the depth copy still made
    dev->BeginScene();
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFF202020, 1.0f, 0);
    RenderAtmosphere(dev, ds, intz, dd, rt, in, false, in.camZ - 6.0f);
    dev->EndScene();
    below = ReadPixel(dev, rt, W / 2, H - 2);
    Check("fog off: frame unchanged, depth copy still valid", fabsf(below - base) < 0.01f && g_zValid, below);
    // under water (fog ends 40 yd away): no height fog
    in.fogEnd = 40;
    dev->BeginScene();
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFF202020, 1.0f, 0);
    RenderAtmosphere(dev, ds, intz, dd, rt, in, true, in.camZ - 6.0f);
    dev->EndScene();
    below = ReadPixel(dev, rt, W / 2, H - 2);
    Check("fog: none when the game's fog ends close (under water)", fabsf(below - base) < 0.01f, below);

    dev->SetDepthStencilSurface(NULL);
    rt->Release(); rtTex->Release(); ds->Release(); intz->Release();
}

// ------------------------------------------------------------ ground mist
static void MistTests(IDirect3DDevice9* dev)
{
    IDirect3DTexture9* intz = NULL; IDirect3DSurface9* ds = NULL;
    if (FAILED(dev->CreateTexture(W, H, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &intz, NULL))) {
        Check("INTZ depth texture (needed for the pass)", false, 0);
        return;
    }
    intz->GetSurfaceLevel(0, &ds);
    IDirect3DTexture9* rtTex = NULL; IDirect3DSurface9* rt = NULL;
    dev->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtTex, NULL);
    rtTex->GetSurfaceLevel(0, &rt);
    dev->SetRenderTarget(0, rt);
    dev->SetDepthStencilSurface(ds);
    D3DVIEWPORT9 vp = { 0, 0, W, H, 0, 1 };
    dev->SetViewport(&vp);
    const float n = 0.5f, f = 1000.0f;
    float proj[16] = {};
    proj[0] = 1.0f; proj[5] = 2.0f; proj[10] = (f + n) / (f - n); proj[11] = 1; proj[14] = -2 * f * n / (f - n);
    AtmosInputs in = {};
    in.vp = vp;
    memcpy(in.proj, proj, sizeof(proj));
    in.depthA = (1 + proj[10]) * 0.5f;
    in.depthB = proj[14] * 0.5f;
    in.farLimit = 1e5f;
    // camera 2 yd above the player's feet, looking along world +x: view z = world x,
    // view x = world y, view y = world z
    in.worldZ[0] = 0; in.worldZ[1] = 1; in.worldZ[2] = 0;
    in.camZ = 102;
    in.fogColor = 0xFF4080C0;
    in.fogEnd = 800;
    in.outdoor = 1;
    in.mistGround = 1;
    float v2w[3][4] = { { 0, 0, 1, 500 }, { 1, 0, 0, 700 }, { 0, 1, 0, 102 } };
    memcpy(in.v2w, v2w, sizeof(v2w));
    in.feet[0] = 500; in.feet[1] = 700; in.feet[2] = 100;

    // bottom half: a wall of ground 20 yd ahead; row 38 meets it at the feet's height
    auto win = [&](float vz) { return in.depthA + in.depthB / vz; };
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000, 1.0f, 0);
    dev->SetVertexShader(NULL); dev->SetPixelShader(NULL);
    dev->SetFVF(D3DFVF_XYZRHW);
    dev->SetRenderState(D3DRS_ZENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->BeginScene();
    float zb = win(20.0f);
    QVtx q[4] = { { 0, H / 2.0f, zb, 1 }, { (float)W, H / 2.0f, zb, 1 }, { 0, (float)H, zb, 1 }, { (float)W, (float)H, zb, 1 } };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(QVtx));
    dev->EndScene();
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    D3DSURFACE_DESC dd;
    ds->GetDesc(&dd);
    const float base = 0x20 / 255.0f;
    auto run = [&](float strength) {
        g_mistStrength = strength;
        dev->BeginScene();
        dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFF202020, 1.0f, 0);
        bool ok = RenderAtmosphere(dev, ds, intz, dd, rt, in, false, in.camZ - 6.0f);
        dev->EndScene();
        return ok;
    };
    g_failed = false; g_fog = 0; g_volOn = 0; g_wetOn = 0;
    g_mist = 1; g_mistDensity = 0.06f; g_mistHeight = 1.2f; g_mistReach = 45; g_mistMax = 0.5f;
    bool ok = run(1.0f);
    float feet = ReadPixel(dev, rt, W / 2, 38, 0), sky = ReadPixel(dev, rt, W / 2, 2, 0);
    float feetRed = ReadPixel(dev, rt, W / 2, 38, 2);
    Check("mist: pass ran", ok && !g_mistBad, ok);
    Check("mist: ground at the player's feet 20 yd ahead is misted", feet > base + 0.02f, feet);
    Check("mist: in the fog's colour (blue rises more than red)", feet > feetRed + 0.01f, feetRed);
    Check("mist: the sky above gets none", fabsf(sky - base) < 0.01f, sky);
    run(2.0f);
    float thick = ReadPixel(dev, rt, W / 2, 38, 0);
    Check("mist: thicker at strength 2", thick > feet + 0.01f, thick);
    g_mist = 0; run(1.0f);
    float off = ReadPixel(dev, rt, W / 2, 38, 0);
    Check("mist off: frame unchanged", fabsf(off - base) < 0.01f, off);
    g_mist = 1; in.outdoor = 0; run(1.0f);
    float indoors = ReadPixel(dev, rt, W / 2, 38, 0);
    Check("mist: none indoors", fabsf(indoors - base) < 0.01f, indoors);
    in.outdoor = 1; in.mistGround = 0; run(1.0f);
    float flying = ReadPixel(dev, rt, W / 2, 38, 0);
    Check("mist: none while flying or swimming", fabsf(flying - base) < 0.01f, flying);
    in.mistGround = 1; in.fogEnd = 40; run(1.0f);
    float under = ReadPixel(dev, rt, W / 2, 38, 0);
    Check("mist: none under water", fabsf(under - base) < 0.01f, under);
    in.fogEnd = 800; in.feet[0] = 500; in.feet[1] = 1000; run(1.0f);
    float away = ReadPixel(dev, rt, W / 2, 38, 0);
    Check("mist: none with the player 300 yd away", fabsf(away - base) < 0.01f, away);
    in.feet[1] = 700; in.feet[2] = 90; run(1.0f);
    float above = ReadPixel(dev, rt, W / 2, 38, 0);
    Check("mist: much less on ground 10 yd above the layer", above < base + (feet - base) * 0.5f, above);
    g_mistStrength = 1.0f;

    // where the layer lies
    g_mistAnchorOk = false; g_mistGround = 1.0f;
    float p[3] = { 0, 0, 50 };
    MistAnchor(p, 0, 55);
    Check("mist anchor: the feet on the ground", fabsf(p[2] - 50) < 0.01f, p[2]);
    p[2] = 52.5f; MistAnchor(p, kMoveFalling, 57);
    Check("mist anchor: a jump keeps it on the ground", fabsf(p[2] - 50) < 0.01f, p[2]);
    p[2] = 40; MistAnchor(p, kMoveFalling, 45);
    Check("mist anchor: a fall takes it down", fabsf(p[2] - 40) < 0.01f, p[2]);
    for (int i = 0; i < 120; ++i) { p[2] = 40; MistAnchor(p, kMoveFlying, 45); }
    Check("mist anchor: flying fades it out", g_mistGround < 0.01f, g_mistGround);
    for (int i = 0; i < 120; ++i) { p[2] = 40; MistAnchor(p, 0, 45); }
    Check("mist anchor: back on the ground, back again", g_mistGround > 0.99f, g_mistGround);

    dev->SetDepthStencilSurface(NULL);
    rt->Release(); rtTex->Release(); ds->Release(); intz->Release();
}

// ------------------------------------------------------------ volumetrics
// A flat wall at view z `wall` over the whole frame, camera level along world +x.
static void VolumeTests(IDirect3DDevice9* dev)
{
    IDirect3DTexture9* intz = NULL; IDirect3DSurface9* ds = NULL;
    IDirect3DTexture9* atlas = NULL; IDirect3DSurface9* atlasDs = NULL;
    IDirect3DTexture9* dummyTex = NULL; IDirect3DSurface9* dummy = NULL;
    IDirect3DTexture9* rtTex = NULL; IDirect3DSurface9* rt = NULL;
    dev->CreateTexture(W, H, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &intz, NULL);
    dev->CreateTexture(512, 256, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &atlas, NULL);
    dev->CreateTexture(512, 256, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &dummyTex, NULL);
    dev->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtTex, NULL);
    if (!intz || !atlas || !dummyTex || !rtTex) { Check("volume test textures", false, 0); return; }
    intz->GetSurfaceLevel(0, &ds); atlas->GetSurfaceLevel(0, &atlasDs);
    dummyTex->GetSurfaceLevel(0, &dummy); rtTex->GetSurfaceLevel(0, &rt);

    // the atlas: in both cascades the left half holds a caster nearest the sun
    // (depth 0: everything under it is shadowed), the right half nothing (lit)
    dev->SetRenderTarget(0, dummy);
    dev->SetDepthStencilSurface(atlasDs);
    dev->Clear(0, NULL, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
    D3DRECT halves[2] = { { 0, 0, 128, 256 }, { 256, 0, 384, 256 } };
    dev->Clear(2, halves, D3DCLEAR_ZBUFFER, 0, 0.0f, 0);

    const float n = 0.5f, f = 1000.0f;
    float proj[16] = {};
    proj[0] = 1.0f; proj[5] = 2.0f; proj[10] = (f + n) / (f - n); proj[11] = 1; proj[14] = -2 * f * n / (f - n);
    D3DVIEWPORT9 vp = { 0, 0, W, H, 0, 1 };
    AtmosInputs in = {};
    in.vp = vp;
    memcpy(in.proj, proj, sizeof(proj));
    in.depthA = (1 + proj[10]) * 0.5f;
    in.depthB = proj[14] * 0.5f;
    in.farLimit = 1e5f;
    in.worldZ[1] = 1;
    in.camZ = 100; in.fogColor = 0xFF4080C0; in.fogEnd = 800; in.outdoor = 1;

    LightingVolume vol = {};
    vol.atlas = atlas; vol.atlasW = 512; vol.atlasH = 256; vol.cascades = 2;
    vol.split = 40; vol.distance = 150;
    for (int c = 0; c < 2; ++c) {
        vol.rows[c][0][0] = 0.5f; vol.rows[c][0][3] = 128.0f + c * 256.0f;   // u from view x
        vol.rows[c][1][3] = 128.0f;                                          // v fixed
        vol.rows[c][2][3] = 0.5f;                                            // depth fixed
    }
    vol.sunV[2] = 1;                         // the sun straight ahead
    vol.sunCol[0] = vol.sunCol[1] = vol.sunCol[2] = 0.9f;
    vol.sunWeight = 1;
    in.vol = &vol;

    g_fog = 0; g_volOn = 1; g_volStrength = 1; g_volDensity = 0.012f; g_volFalloff = 30; g_volFloor = 0.25f;
    g_volDistance = 150; g_volAniso = 0.6f; g_volPhase = 0.12f; g_volGlow = 0.035f;
    D3DSURFACE_DESC dd;
    ds->GetDesc(&dd);
    const float base = 0x20 / 255.0f;

    auto run = [&](float wall) {
        dev->SetRenderTarget(0, rt);
        dev->SetDepthStencilSurface(ds);
        dev->SetViewport(&vp);
        dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF202020, in.depthA + in.depthB / wall, 0);
        dev->BeginScene();
        RenderAtmosphere(dev, ds, intz, dd, rt, in, false, in.camZ - 6.0f);
        dev->EndScene();
    };

    run(200);
    // view x < 0 (left) is shadowed, x > 0 lit; the middle row looks straight at the sun
    float l = ReadPixel(dev, rt, W / 4, H / 2), r = ReadPixel(dev, rt, 3 * W / 4, H / 2);
    Check("shafts: lit air brightens the frame", r > base + 0.08f, r);
    Check("shafts: shadowed air does not", l < base + 0.03f, l);
    float edge = ReadPixel(dev, rt, 3 * W / 4, 2);
    Check("shafts: less light away from the sun", edge < r, edge);
    IDirect3DSurface9* curDs = NULL; IDirect3DSurface9* curRt = NULL; IDirect3DBaseTexture9* t1 = NULL;
    dev->GetDepthStencilSurface(&curDs); dev->GetRenderTarget(0, &curRt); dev->GetTexture(1, &t1);
    Check("shafts: depth buffer, target and sampler 1 put back", curDs == ds && curRt == rt && !t1, 1);
    if (curDs) curDs->Release(); if (curRt) curRt->Release(); if (t1) t1->Release();

    g_volStrength = 0;
    run(200);
    r = ReadPixel(dev, rt, 3 * W / 4, H / 2);
    Check("strength 0: frame unchanged", fabsf(r - base) < 0.01f, r);
    g_volStrength = 1; g_volOn = 1;
    in.vol = NULL;
    run(200);
    r = ReadPixel(dev, rt, 3 * W / 4, H / 2);
    Check("volumetrics off: frame unchanged", fabsf(r - base) < 0.01f, r);
    in.vol = &vol;
    in.fogEnd = 40;
    run(200);
    r = ReadPixel(dev, rt, 3 * W / 4, H / 2);
    Check("under water: no shafts", fabsf(r - base) < 0.01f, r);
    in.fogEnd = 800;
    vol.atlas = NULL;
    run(200);
    r = ReadPixel(dev, rt, 3 * W / 4, H / 2);
    Check("no sun map (shadows off): no shafts", fabsf(r - base) < 0.01f, r);

    // a point light left of centre, 20 yd out (ndc x -0.25 = column 48)
    vol.lights = 1;
    vol.light[0].pos[0] = -5; vol.light[0].pos[2] = 20; vol.light[0].radius = 4;
    vol.light[0].col[0] = 1.0f; vol.light[0].col[1] = 0.6f; vol.light[0].col[2] = 0.2f;
    run(200);
    float at = ReadPixel(dev, rt, 48, H / 2), away = ReadPixel(dev, rt, 110, H / 2);
    Check("point light: glows in the air around it", at > base + 0.05f, at);
    Check("point light: nothing outside its sphere", fabsf(away - base) < 0.01f, away);
    float blue = ReadPixel(dev, rt, 48, H / 2, 0);
    Check("point light: in the light's colour", blue < at - 0.02f, blue);
    run(10);                                  // a wall in front of the light
    at = ReadPixel(dev, rt, 48, H / 2);
    Check("point light: hidden behind a nearer wall", fabsf(at - base) < 0.01f, at);

    g_volOn = 1;
    dev->SetDepthStencilSurface(NULL);
    rt->Release(); rtTex->Release(); dummy->Release(); dummyTex->Release();
    atlasDs->Release(); atlas->Release(); ds->Release(); intz->Release();
}

static void BaseTests()
{
    g_baseInit = false; g_fogBelow = 6; g_fogRise = 3;
    float cam[3] = { 0, 0, 100 };
    float b0 = FogBase(100, cam);
    cam[2] = 50;
    float b1 = FogBase(50, cam);
    Check("fog base: starts 6 yd under the camera", fabsf(b0 - 94) < 0.01f, b0);
    Check("fog base: follows the camera down at once", fabsf(b1 - 44) < 0.01f, b1);
    g_lastTick = GetTickCount() - 1000;
    cam[2] = 100;
    float b2 = FogBase(100, cam);
    Check("fog base: climbs back slowly (3 yd in a second)", b2 > 44.5f && b2 < 47.5f, b2);
    cam[0] = 500;
    float b3 = FogBase(100, cam);
    Check("fog base: a teleport resets it", fabsf(b3 - 94) < 0.01f, b3);
}

// ------------------------------------------------------------ weather
// Camera level along world +x, 3 yd over a floor; a red wall 30 yd ahead fills
// the upper left quarter, the upper right is sky.
static void WeatherTests(IDirect3DDevice9* dev)
{
    IDirect3DTexture9* intz = NULL; IDirect3DSurface9* ds = NULL;
    IDirect3DTexture9* rtTex = NULL; IDirect3DSurface9* rt = NULL;
    dev->CreateTexture(W, H, 1, D3DUSAGE_DEPTHSTENCIL, kIntz, D3DPOOL_DEFAULT, &intz, NULL);
    dev->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtTex, NULL);
    if (!intz || !rtTex) { Check("weather test textures", false, 0); return; }
    intz->GetSurfaceLevel(0, &ds); rtTex->GetSurfaceLevel(0, &rt);

    const float n = 0.5f, f = 1000.0f;
    float proj[16] = {};
    proj[0] = 1.0f; proj[5] = 2.0f; proj[10] = (f + n) / (f - n); proj[11] = 1; proj[14] = -2 * f * n / (f - n);
    D3DVIEWPORT9 vp = { 0, 0, W, H, 0, 1 };
    AtmosInputs in = {};
    in.vp = vp;
    memcpy(in.proj, proj, sizeof(proj));
    in.depthA = (1 + proj[10]) * 0.5f;
    in.depthB = proj[14] * 0.5f;
    in.farLimit = 1e5f;
    in.worldZ[1] = 1;
    in.camZ = 100; in.fogColor = 0xFF8090A0; in.fogEnd = 800; in.outdoor = 1;
    in.v2w[0][2] = 1; in.v2w[1][0] = -1; in.v2w[2][1] = 1; in.v2w[2][3] = 100;
    in.light[0] = in.light[1] = in.light[2] = 0.8f;
    D3DSURFACE_DESC dd;
    ds->GetDesc(&dd);
    g_fog = 0; g_volOn = 0; g_wetOn = 1;
    auto win = [&](float vz) { return in.depthA + in.depthB / vz; };

    struct CVtx { float x, y, z, rhw; DWORD c; };
    auto quad = [&](float x0, float y0, float x1, float y1, float d0, float d1, DWORD c) {
        CVtx q[4] = { { x0, y0, d0, 1, c }, { x1, y0, d0, 1, c }, { x0, y1, d1, 1, c }, { x1, y1, d1, 1, c } };
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(CVtx));
    };
    auto run = [&](float wallZ) {
        dev->SetRenderTarget(0, rt);
        dev->SetDepthStencilSurface(ds);
        dev->SetViewport(&vp);
        dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF404040, 1.0f, 0);
        dev->SetVertexShader(NULL); dev->SetPixelShader(NULL);
        dev->SetTexture(0, NULL);
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        dev->SetRenderState(D3DRS_ZENABLE, TRUE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);
        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        dev->BeginScene();
        // floor: 1/vz is linear down the screen: vz = 3 * p5 / -ndc.y
        float top = H * 0.525f;
        float zTop = 3.0f * 2.0f / ((top / H) * 2 - 1), zBot = 3.0f * 2.0f;
        quad(0, top, (float)W, (float)H, win(zTop), win(zBot), 0xFF606060);
        if (wallZ > 0) quad(0, 0, W / 2.0f, H / 2.0f, win(wallZ), win(wallZ), 0xFFC02020);
        RenderAtmosphere(dev, ds, intz, dd, rt, in, false, in.camZ - 6.0f);
        dev->EndScene();
    };

    const int fx = W / 4, fy = H - 6;
    const float floor0 = 0x60 / 255.0f, wall0 = 0xC0 / 255.0f, sky0 = 0x40 / 255.0f;
    in.wet = 0; run(30);
    Check("wet: dry world unchanged", fabsf(ReadPixel(dev, rt, fx, fy) - floor0) < 0.01f, ReadPixel(dev, rt, fx, fy));
    in.wet = 1; in.rain = 0; run(30);
    float fl = ReadPixel(dev, rt, fx, fy), wall = ReadPixel(dev, rt, W / 4, H / 4, 2);
    float sky = ReadPixel(dev, rt, 3 * W / 4, H / 4);
    Check("wet: the floor changes", fabsf(fl - floor0) > 0.04f, fl);
    Check("wet: the wall darkens a little", wall < wall0 - 0.03f && wall > wall0 * 0.7f, wall);
    Check("wet: the sky does not", fabsf(sky - sky0) < 0.01f, sky);
    // how far the red wall shows up in the floor (reflections)
    float red = 0;
    for (int y = H / 2 + 3; y < (int)H; ++y)
        for (int x = 8; x < (int)W / 2 - 8; ++x) {
            float d = ReadPixel(dev, rt, x, y, 2) - ReadPixel(dev, rt, x, y, 1);
            if (d > red) red = d;
        }
    Check("wet: the floor mirrors the red wall somewhere", red > 0.02f, red);
    in.outdoor = 0; run(30);
    Check("wet: nothing indoors", fabsf(ReadPixel(dev, rt, fx, fy) - floor0) < 0.01f, 0);
    in.outdoor = 1; g_wetOn = 0; run(30);
    Check("wet: switch off, unchanged", fabsf(ReadPixel(dev, rt, fx, fy) - floor0) < 0.01f, 0);
    g_wetOn = 1; in.wet = 0;

    // drops
    run(-1);
    g_frame += 1;
    DropFrame df = {};
    df.frame = g_frame; df.vp = vp;
    df.proj[0] = 1; df.proj[1] = 2;
    df.w2v[0][1] = -1; df.w2v[1][2] = 1; df.w2v[2][0] = 1;
    df.cam[2] = 100; df.outdoor = 1;
    df.light[0] = df.light[1] = df.light[2] = 0.9f;
    g_precipDensity = 2.0f;
    int lit = 0, drawn = 0;
    auto drops = [&](int type, float intensity) {
        dev->SetRenderTarget(0, rt);
        dev->SetViewport(&vp);
        dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        WeatherNow w = { type, intensity };
        dev->BeginScene();
        drawn = RenderDrops(dev, df, w, 12.5f);
        dev->EndScene();
        lit = 0;
        for (int y = 0; y < (int)H; y += 1)
            for (int x = 0; x < (int)W; x += 1)
                if (ReadPixel(dev, rt, x, y) > 0.03f) ++lit;
    };
    drops(1, 1.0f);
    Check("rain: drops drawn and seen", drawn == 12000 && lit > 40, (float)lit);
    int rain = lit;
    drops(1, 0.2f);
    Check("rain: lighter rain draws fewer", drawn == 2400 && lit < rain, (float)lit);
    drops(2, 1.0f);
    Check("snow: flakes drawn and seen", drawn == 9000 && lit > 40, (float)lit);
    drops(3, 1.0f);
    Check("sandstorm: none of ours", drawn == 0 && lit == 0, (float)lit);
    drops(1, 0.0f);
    Check("no weather: none", drawn == 0, (float)drawn);
    DWORD blend = 1;
    dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    Check("rain: state put back", blend == FALSE, (float)blend);
    g_precipDensity = 1.0f;

    // wetness over time: soaks in heavy rain, dries after, a teleport starts dry
    float cam[2] = { 0, 0 };
    DWORD t = 1000;
    g_wet = 0; g_wetTick = 0; g_wetAt[0] = g_wetAt[1] = 0;
    WeatherNow heavy = { 1, 1.0f }, none = { 0, 0.0f };
    for (int i = 0; i < 40; ++i) UpdateWetness(heavy, cam, t += 1000);
    Check("wetness: soaked after 40 s of heavy rain", g_wet > 0.95f, g_wet);
    for (int i = 0; i < 80; ++i) UpdateWetness(none, cam, t += 1000);
    Check("wetness: dry 80 s after", g_wet == 0.0f, g_wet);
    for (int i = 0; i < 40; ++i) UpdateWetness(heavy, cam, t += 1000);
    cam[0] = 5000;
    UpdateWetness(none, cam, t += 16);
    Check("wetness: a teleport starts dry", g_wet == 0.0f, g_wet);

    dev->SetDepthStencilSurface(NULL);
    rt->Release(); rtTex->Release(); ds->Release(); intz->Release();
}

int main(int argc, char** argv)
{
    const char* dir = argc > 1 ? argv[1] : "fixtures";
    strcpy_s(g_dir, sizeof(g_dir), ".\\");
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) { printf("no Direct3D 9\n"); return 2; }
    HWND wnd = CreateWindowA("STATIC", "atmos", WS_OVERLAPPEDWINDOW, 0, 0, W, H, NULL, NULL, NULL, NULL);
    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.BackBufferWidth = W; pp.BackBufferHeight = H; pp.hDeviceWindow = wnd;
    IDirect3DDevice9* dev = NULL;
    if (FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp,
                                 &dev))) {
        printf("no device\n");
        return 2;
    }
    printf("patch:\n");
    LoadTail();
    PatchAll(dev, dir);
    PatchModels(dev, dir);
    printf("soft particles:\n");
    SoftTests(dev, dir, 3);
    SoftTests(dev, dir, 2);
    printf("fog on transparent draws:\n");
    FogTests(dev, dir);
    printf("depth copy + height fog:\n");
    DepthAndFog(dev, d3d);
    printf("ground mist:\n");
    MistTests(dev);
    printf("volumetrics:\n");
    VolumeTests(dev);
    WeatherTests(dev);
    printf("fog base height:\n");
    BaseTests();
    printf("reset:\n");
    HRESULT hr = dev->Reset(&pp);
    Check("Reset succeeds (our depth copy released by the chained hook)", SUCCEEDED(hr) && !g_zTex, hr);
    DropCache();
    ReleaseFrameObjects();
    dev->Release();
    d3d->Release();
    printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
