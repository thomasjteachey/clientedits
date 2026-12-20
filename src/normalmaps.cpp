// normalmaps.cpp - texture normal maps for the 3.3.5a world (material lighting,
// phase 2; phase 1 is materials.cpp's screen-space detail). Always on while
// Surface detail is (Video Options > Centurion Graphics > Lighting >
// Surfaces); it had its own box and [Materials] NormalMaps until 2026-12-20.
//
// WHAT IT DOES
//   1. Names. When the D3D backend creates the Direct3D texture of a CGxTex
//      (0x6A2C00, called from 7 sites, all re-pointed here), the CGxTex's
//      owner is the CTexture that loaded it (its upload callback's user
//      argument), whose BLP path we copy onto the Direct3D texture as private
//      data (kGuidName). Textures that are not BLPs (render targets, fonts,
//      the game's own generated ones) get no name.
//   2. Maps. At the first opaque world draw that uses a texture in sampler 0,
//      its normal map is made once and hung on it (private data, IUnknown: it
//      dies with the texture):
//        - <path>_n.blp read through the game's own file API (SFile: MPQs and
//          their patches, so a patch MPQ can carry them), BLP2 palette / DXT1 /
//          DXT3 / DXT5 / A8R8G8B8; RG = the normal's x (toward +u) and y
//          (toward +v, down the image), A = gloss (1 = mirror). Or else
//        - generated from the diffuse on the GPU (materials_shaders.hlsl
//          PS_GenNormal, one pass per mip level, read back into a managed
//          texture so it survives a Reset): height = log luma, the same
//          detail phase 1 finds on screen, but from the texture itself.
//      PerFrame maps at most each frame; a texture still waiting draws without.
//   3. The G-buffer. Opaque world draws (z on, no blending, the frame's world
//      target with lighting.cpp's INTZ depth bound) run with a patched copy of
//      their pixel shader and an A8R8G8B8 render target 1:
//        full (ps_3_0 with plain texlds from 2D samplers K < 8 off input
//             registers): each such read also samples stage K's normal map,
//             bound at stage 8 + K, at the same coordinates, and turns it into
//             a height slope along screen x / y (the normal's slope along the
//             texture's u and v, turned by the screen-space derivatives of the
//             coordinates) + gloss. Those follow the shader's own movs and lrps,
//             so terrain (Terrain1..3: up to four layers lrp'd by the alpha
//             texture) gets its layers' slopes mixed exactly as their colours;
//             a model or building gets its diffuse's (stage 0). rg = the slope
//             * 0.25 + 0.5, b = gloss, a = 1. A layer without a map (yet) reads
//             a flat 1x1 map; a texture that is not a BLP never gets one;
//        zero (everything else, or no map): a = 0, so materials.cpp falls back
//             to the screen-space detail there, and a surface in front of a
//             mapped one never shows the one behind.
//      The patched copies are cached per original shader (kept alive with a
//      reference). The G-buffer is cleared at the first world draw after each
//      Present; materials.cpp reads it in its pass at 0x4F9138 and ends the
//      world: nothing is written after that until the next frame.
//
// WOW.EXE 3.3.5a 12340 ADDRESSES (read statically 2026-12-20, docs/MATERIAL_LIGHTING_RE.md)
//   0x006A2C00  CGxDeviceD3d texture create: thiscall(device, CGxTex*), ret 4.
//               Calls IDirect3DDevice9::CreateTexture (vtable +0x5C, 0x6A2D20),
//               stores the texture at CGxTex+0x38. Called from 0x68F7E4,
//               0x68F92A, 0x68F979, 0x68F9D3, 0x6A309C, 0x6A3101, 0x6A3211.
//   CGxTex      +0x30 the upload callback's user argument (the CTexture for a
//               BLP), +0x34 the callback (0x6A2D80 calls [+0x34] with [+0x30]),
//               +0x38 IDirect3DBaseTexture9*.
//   CTexture    +0x6C its path (MAX_PATH; TextureCreate 0x4B9760 -> 0x4B9604
//               copies it there).
//   0x00424B50  SFile::OpenFileEx stdcall(archive 0, name, flags, HANDLE*)
//   0x00422530  SFile::ReadFile stdcall(h, buffer, bytes, DWORD* read, 0, 0)
//   0x00422910  SFile::CloseFile stdcall(h)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "normalmaps.h"
#include "materials_shaders.h"
#include "renderscale.h"

// ------------------------------------------------------------------ client ABI
static const DWORD kTexCreate         = 0x006A2C00;
static const BYTE  kTexCreateSig[]    = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x18, 0x53, 0x56, 0x8B, 0x75, 0x08, 0x57 };
static const DWORD kTexCreateSites[]  = { 0x0068F7E4, 0x0068F92A, 0x0068F979, 0x0068F9D3, 0x006A309C, 0x006A3101,
                                          0x006A3211 };
static const int   kSites             = sizeof(kTexCreateSites) / sizeof(kTexCreateSites[0]);
static const DWORD kGxTex_User = 0x30, kGxTex_Callback = 0x34, kGxTex_D3D = 0x38;
static const DWORD kCTex_Name  = 0x6C;
static const DWORD kSFileOpen         = 0x00424B50;
static const BYTE  kSFileOpenSig[]    = { 0x55, 0x8B, 0xEC, 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF };
static const DWORD kSFileRead         = 0x00422530;
static const BYTE  kSFileReadSig[]    = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x00, 0x01, 0x00, 0x00, 0x56, 0x33, 0xF6 };
static const DWORD kSFileClose        = 0x00422910;
static const BYTE  kSFileCloseSig[]   = { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x75, 0x08, 0x85, 0xF6 };
typedef int   (__stdcall*  SFileOpen_t)(void* archive, const char* name, DWORD flags, void** out);
typedef int   (__stdcall*  SFileRead_t)(void* h, void* buf, DWORD bytes, DWORD* read, void* overlapped, DWORD flags);
typedef int   (__stdcall*  SFileClose_t)(void* h);
typedef DWORD (__thiscall* TexCreate_t)(void* device, void* gxTex);
typedef HRESULT (__stdcall* Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
typedef HRESULT (__stdcall* Present_t)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
static const int kVtReset = 16, kVtPresent = 17;
static const D3DFORMAT kIntz = (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z');

// {6C1E7A52-3B0D-4F8E-9A51-2C7D90E14B31} the texture's BLP path (bytes)
static const GUID kGuidName = { 0x6c1e7a52, 0x3b0d, 0x4f8e, { 0x9a, 0x51, 0x2c, 0x7d, 0x90, 0xe1, 0x4b, 0x31 } };
// {6C1E7A53-3B0D-4F8E-9A51-2C7D90E14B31} its normal map (IUnknown; g_none = it has none)
static const GUID kGuidMap  = { 0x6c1e7a53, 0x3b0d, 0x4f8e, { 0x9a, 0x51, 0x2c, 0x7d, 0x90, 0xe1, 0x4b, 0x31 } };

// ------------------------------------------------------------------ state
static char  g_dir[MAX_PATH];
static NormalMapSettings g_set = { false, true, true, 1.5f, 6.0f, 4, 512, 1.0f, 80.0f, 250.0f, false };
static bool  g_installed = false, g_namesOk = false, g_fileOk = false, g_failed = false;
static TexCreate_t g_texCreate = (TexCreate_t)kTexCreate;
static IDirect3DDevice9*       g_dev     = NULL;
static IDirect3DTexture9*      g_gbTex   = NULL;      // render target 1
static IDirect3DSurface9*      g_gbSurf  = NULL;
static UINT                    g_gbW = 0, g_gbH = 0;
static bool                    g_gbClear = false;     // cleared this frame
static bool                    g_newFrame = true, g_afterWorld = false;
static int                     g_budget = 4;
static IDirect3DTexture9*      g_none    = NULL;      // "this texture has no map"
static IDirect3DTexture9*      g_flat    = NULL;      // bound for a layer without a map: flat, gloss 0.5
static IDirect3DTexture9*      g_scratch = NULL;      // generation: one level at a time
static IDirect3DSurface9*      g_scratchSurf = NULL;
static IDirect3DSurface9*      g_readback = NULL;
static UINT                    g_scratchSize = 0;
static IDirect3DVertexDeclaration9* g_decl = NULL;
static IDirect3DVertexShader9* g_vs = NULL;
static IDirect3DPixelShader9*  g_psGen = NULL;
static IDirect3DStateBlock9*   g_genState = NULL;
static Reset_t   g_realReset = NULL;
static Present_t g_realPresent = NULL;
static DWORD     g_frames = 0;
static bool      g_indepMask = false, g_indepDepth = false;   // D3DPMISCCAPS_INDEPENDENTWRITEMASKS / MRTINDEPENDENTBITDEPTHS
// counters for the log
static unsigned g_nTagged = 0, g_nLoaded = 0, g_nGenerated = 0, g_nNone = 0, g_nFull = 0, g_nZero = 0,
                g_nPsFull = 0, g_nPsZero = 0, g_nPsBad = 0, g_nPs2 = 0, g_nPs3 = 0, g_nPsLayered = 0,
                g_nLayered = 0, g_nMismatch = 0, g_nUnitFlat = 0;

static void Log(const char* fmt, ...)
{
    char path[MAX_PATH];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "%sAnimSpeedFix.log", g_dir);
    char msg[768];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf_s(msg, sizeof(msg) - 2, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strlen(msg);
    char line[900];
    int len = _snprintf_s(line, sizeof(line), _TRUNCATE, "[normalmaps pid%lu] %s\r\n", GetCurrentProcessId(), msg);
    if (len < 0) return;
    HANDLE h = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w;
    WriteFile(h, line, (DWORD)len, &w, NULL);
    CloseHandle(h);
}

static bool Readable(const void* p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!p || !VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    return (const BYTE*)p + n <= (const BYTE*)mbi.BaseAddress + mbi.RegionSize;
}

static bool Sig(DWORD at, const BYTE* sig, size_t n, const char* what)
{
    if (Readable((const void*)at, n) && memcmp((const void*)at, sig, n) == 0)
        return true;
    Log("%s at 0x%08X does not match (another client build?)", what, at);
    return false;
}

static DWORD CallTarget(DWORD site)
{
    if (!Readable((const void*)site, 5) || *(const BYTE*)site != 0xE8) return 0;
    return site + 5 + *(const LONG*)(site + 1);
}

static bool WriteCall(DWORD site, void* to)
{
    DWORD old;
    if (!VirtualProtect((void*)site, 5, PAGE_EXECUTE_READWRITE, &old))
        return false;
    *(BYTE*)site = 0xE8;
    *(LONG*)(site + 1) = (LONG)((DWORD)to - (site + 5));
    VirtualProtect((void*)site, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, 5);
    return true;
}

static void SafeRelease(IUnknown*& p)
{
    if (p) { p->Release(); p = NULL; }
}
#define RELEASE(p) SafeRelease((IUnknown*&)(p))

// ============================================================ 1. names
// A BLP path as CTexture keeps it: printable, ends in .blp.
static int BlpPathLen(const char* s)
{
    if (!Readable(s, 8)) return 0;
    int n = 0;
    while (n < MAX_PATH - 1) {
        if (!Readable(s + n, 1)) return 0;
        char c = s[n];
        if (!c) break;
        if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7E) return 0;
        ++n;
    }
    if (n < 5 || n >= MAX_PATH - 1 || _stricmp(s + n - 4, ".blp") != 0) return 0;
    return n;
}

static void TagTexture(const BYTE* gxTex)
{
    if (!Readable(gxTex, kGxTex_D3D + 4)) return;
    IDirect3DBaseTexture9* t = *(IDirect3DBaseTexture9* const*)(gxTex + kGxTex_D3D);
    const BYTE* owner = *(const BYTE* const*)(gxTex + kGxTex_User);
    DWORD cb = *(const DWORD*)(gxTex + kGxTex_Callback);
    if (!t || !owner || cb < 0x00401000 || cb >= 0x009D0000 || !Readable(owner, kCTex_Name + 8))
        return;
    const char* name = (const char*)(owner + kCTex_Name);
    int n = BlpPathLen(name);
    if (!n) return;
    if (SUCCEEDED(t->SetPrivateData(kGuidName, name, (DWORD)n + 1, 0)))
        ++g_nTagged;
}

static DWORD __fastcall TexCreateHook(void* device, void* /*edx*/, void* gxTex)
{
    DWORD r = g_texCreate(device, gxTex);
    if (g_namesOk && !g_failed) {
        __try { TagTexture((const BYTE*)gxTex); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    return r;
}

// ============================================================ 2. maps
// The whole file through the game's file API, or NULL. free() the result.
static BYTE* ReadGameFile(const char* name, DWORD& size)
{
    size = 0;
    if (!g_fileOk) return NULL;
    void* h = NULL;
    __try {
        if (!((SFileOpen_t)kSFileOpen)(NULL, name, 0, &h) || !h)
            return NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
    DWORD cap = 1 << 20;
    BYTE* buf = (BYTE*)malloc(cap);
    __try {
        for (;;) {
            if (!buf) break;
            if (size == cap) {
                if (cap >= (32u << 20)) { free(buf); buf = NULL; break; }
                BYTE* more = (BYTE*)realloc(buf, cap * 2);
                if (!more) { free(buf); buf = NULL; break; }
                buf = more; cap *= 2;
            }
            DWORD want = cap - size, got = 0;
            ((SFileRead_t)kSFileRead)(h, buf + size, want, &got, NULL, 0);
            if (got > want) got = want;
            size += got;
            if (got < want) break;
        }
        ((SFileClose_t)kSFileClose)(h);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (buf) free(buf);
        return NULL;
    }
    return buf;
}

// BLP2 -> a managed texture (palette / DXT1 / DXT3 / DXT5 / A8R8G8B8), or NULL.
static IDirect3DTexture9* LoadBlp(IDirect3DDevice9* dev, const BYTE* d, DWORD n)
{
    if (n < 1172 || memcmp(d, "BLP2", 4) != 0) return NULL;
    BYTE comp = d[8], alphaDepth = d[9], alphaType = d[10], hasMips = d[11];
    UINT w = *(const UINT*)(d + 12), h = *(const UINT*)(d + 16);
    const DWORD* offs = (const DWORD*)(d + 20);
    const DWORD* sizes = (const DWORD*)(d + 84);
    const DWORD* pal = (const DWORD*)(d + 148);
    if (!w || !h || w > 4096 || h > 4096) return NULL;
    UINT levels = 0;
    for (UINT i = 0; i < 16; ++i) {
        UINT lw = w >> i ? w >> i : 1, lh = h >> i ? h >> i : 1;
        if (!sizes[i] || offs[i] + sizes[i] > n) break;
        ++levels;
        if ((lw == 1 && lh == 1) || !hasMips) break;
    }
    if (!levels) return NULL;
    D3DFORMAT fmt;
    UINT blockBytes = 0;
    if (comp == 2) {
        fmt = alphaType == 7 ? D3DFMT_DXT5 : alphaType == 1 ? D3DFMT_DXT3 : D3DFMT_DXT1;
        blockBytes = fmt == D3DFMT_DXT1 ? 8 : 16;
        if (fmt == D3DFMT_DXT1) fmt = D3DFMT_DXT5;   // re-blocked with a constant alpha: gloss 0.5
    } else if (comp == 1 || comp == 3) {
        fmt = D3DFMT_A8R8G8B8;
    } else {
        return NULL;
    }
    IDirect3DTexture9* tex = NULL;
    if (FAILED(dev->CreateTexture(w, h, levels, 0, fmt, D3DPOOL_MANAGED, &tex, NULL)))
        return NULL;
    for (UINT l = 0; l < levels; ++l) {
        UINT lw = w >> l ? w >> l : 1, lh = h >> l ? h >> l : 1;
        const BYTE* src = d + offs[l];
        DWORD avail = sizes[l];
        D3DLOCKED_RECT lr;
        if (FAILED(tex->LockRect(l, &lr, NULL, 0))) { tex->Release(); return NULL; }
        bool ok = true;
        if (comp == 2) {
            UINT bw = (lw + 3) / 4, bh = (lh + 3) / 4;
            if ((DWORD)(bw * bh * blockBytes) > avail) ok = false;
            else if (blockBytes == 8) {                // DXT1 -> DXT5: alpha block 128,128 + its colour block
                static const BYTE kAlpha[8] = { 128, 128, 0, 0, 0, 0, 0, 0 };
                for (UINT y = 0; y < bh; ++y) {
                    BYTE* row = (BYTE*)lr.pBits + y * lr.Pitch;
                    for (UINT x = 0; x < bw; ++x) {
                        memcpy(row + x * 16, kAlpha, 8);
                        memcpy(row + x * 16 + 8, src + (y * bw + x) * 8, 8);
                    }
                }
            } else
                for (UINT y = 0; y < bh; ++y)
                    memcpy((BYTE*)lr.pBits + y * lr.Pitch, src + y * bw * blockBytes, bw * blockBytes);
        } else if (comp == 3) {
            if ((DWORD)(lw * lh * 4) > avail) ok = false;
            else
                for (UINT y = 0; y < lh; ++y) {
                    BYTE* row = (BYTE*)lr.pBits + y * lr.Pitch;
                    memcpy(row, src + y * lw * 4, lw * 4);
                    if (!alphaDepth)
                        for (UINT x = 0; x < lw; ++x) row[x * 4 + 3] = 128;   // no alpha: gloss 0.5
                }
        } else {
            DWORD px = lw * lh;
            DWORD alphaBytes = (px * alphaDepth + 7) / 8;
            if (px + alphaBytes > avail) ok = false;
            else
                for (UINT y = 0; y < lh; ++y) {
                    DWORD* row = (DWORD*)((BYTE*)lr.pBits + y * lr.Pitch);
                    for (UINT x = 0; x < lw; ++x) {
                        DWORD i = y * lw + x;
                        DWORD c = pal[src[i]] & 0x00FFFFFF;
                        DWORD a = 128;           // no alpha: gloss 0.5
                        const BYTE* ab = src + px;
                        if (alphaDepth == 8) a = ab[i];
                        else if (alphaDepth == 4) a = ((ab[i >> 1] >> ((i & 1) * 4)) & 0xF) * 17;
                        else if (alphaDepth == 1) a = (ab[i >> 3] >> (i & 7)) & 1 ? 255 : 0;
                        row[x] = c | (a << 24);
                    }
                }
        }
        tex->UnlockRect(l);
        if (!ok) { tex->Release(); return NULL; }
    }
    return tex;
}

// The normal-map pack's files (scripts/make_normal_pack.py) end in a 24-byte
// trailer naming the diffuse each was made from: 'CNM1', the source's width and
// height, a check level's width and height (u16 each), then the CRC-32 of that
// level's DXT blocks in Foo.blp and in Foo_s.blp (0: none). An optional art pack
// (HD Textures, Alt World) swaps the diffuse under the same name: then the map
// is skipped and one is generated from the texture really drawn.
static DWORD Crc32(DWORD crc, const BYTE* p, size_t n)
{
    static DWORD table[256];
    if (!table[1])
        for (DWORD i = 0; i < 256; ++i) {
            DWORD c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    crc = ~crc;
    while (n--) crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

static bool MatchesDiffuse(IDirect3DBaseTexture9* base, const BYTE* data, DWORD size)
{
    if (size < 1172 + 24 || memcmp(data + size - 24, "CNM1", 4) != 0) return true;    // no trailer: trusted
    const BYTE* t = data + size - 24;
    UINT sw = *(const WORD*)(t + 4), sh = *(const WORD*)(t + 6), lw = *(const WORD*)(t + 8), lh = *(const WORD*)(t + 10);
    DWORD c0 = *(const DWORD*)(t + 12), c1 = *(const DWORD*)(t + 16);
    if (!base || base->GetType() != D3DRTYPE_TEXTURE || !sw || !sh) return true;
    IDirect3DTexture9* tex = (IDirect3DTexture9*)base;
    D3DSURFACE_DESC d0;
    if (FAILED(tex->GetLevelDesc(0, &d0))) return true;
    if ((UINT64)d0.Width * sh != (UINT64)d0.Height * sw || d0.Width > sw)
        return false;                     // another shape, or bigger: not the texture it was made from
    if (!c0 && !c1) return true;
    UINT bb = d0.Format == D3DFMT_DXT1 ? 8 : (d0.Format == D3DFMT_DXT3 || d0.Format == D3DFMT_DXT5) ? 16 : 0;
    if (!bb) return true;                 // only DXT data is compared
    for (UINT l = 0; l < tex->GetLevelCount(); ++l) {
        D3DSURFACE_DESC d;
        if (FAILED(tex->GetLevelDesc(l, &d)) || d.Width != lw || d.Height != lh) continue;
        D3DLOCKED_RECT lr;
        if (FAILED(tex->LockRect(l, &lr, NULL, D3DLOCK_READONLY))) return true;
        UINT bw = (lw + 3) / 4, bh = (lh + 3) / 4;
        DWORD crc = 0;
        for (UINT y = 0; y < bh; ++y) crc = Crc32(crc, (const BYTE*)lr.pBits + y * lr.Pitch, bw * bb);
        tex->UnlockRect(l);
        return crc == c0 || crc == c1;
    }
    return true;
}

static IDirect3DTexture9* LoadMapFile(IDirect3DDevice9* dev, const char* diffuse, IDirect3DBaseTexture9* base)
{
    char name[MAX_PATH + 8];
    size_t n = strlen(diffuse);
    if (n < 5 || n + 3 >= sizeof(name)) return NULL;
    memcpy(name, diffuse, n - 4);
    strcpy_s(name + n - 4, sizeof(name) - (n - 4), "_n.blp");
    DWORD size = 0;
    BYTE* data = ReadGameFile(name, size);
    if (!data && n > 6 && _stricmp(diffuse + n - 6, "_s.blp") == 0) {
        // a terrain layer's specular texture (Foo_s.blp): its map is Foo_n.blp
        strcpy_s(name + n - 6, sizeof(name) - (n - 6), "_n.blp");
        data = ReadGameFile(name, size);
    }
    if (!data) return NULL;
    if (!MatchesDiffuse(base, data, size)) {
        if (g_nMismatch++ < 20) Log("%s was made for another %s (an art pack swaps it): generated instead", name, diffuse);
        free(data);
        return NULL;
    }
    IDirect3DTexture9* t = LoadBlp(dev, data, size);
    free(data);
    if (!t) Log("%s: not a BLP2 this loader reads (palette, DXT1/3/5 or A8R8G8B8): skipped", name);
    else if (g_nLoaded < 20) Log("loaded %s", name);
    return t;
}

static bool EnsureGenObjects(IDirect3DDevice9* dev)
{
    if (!g_decl) {
        static const D3DVERTEXELEMENT9 el[] = {
            { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
            D3DDECL_END()
        };
        if (FAILED(dev->CreateVertexDeclaration(el, &g_decl)) ||
            FAILED(dev->CreateVertexShader((const DWORD*)kMaterialsVS, &g_vs)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kMaterialsGenPS, &g_psGen))) {
            RELEASE(g_decl); RELEASE(g_vs); RELEASE(g_psGen);
            return false;
        }
    }
    UINT size = (UINT)g_set.maxSize;
    if (g_scratch && g_scratchSize != size) { RELEASE(g_scratchSurf); RELEASE(g_scratch); RELEASE(g_readback); }
    if (!g_scratch) {
        if (FAILED(dev->CreateTexture(size, size, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT,
                                      &g_scratch, NULL)) ||
            FAILED(g_scratch->GetSurfaceLevel(0, &g_scratchSurf)) ||
            FAILED(dev->CreateOffscreenPlainSurface(size, size, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &g_readback,
                                                    NULL))) {
            RELEASE(g_scratchSurf); RELEASE(g_scratch); RELEASE(g_readback);
            return false;
        }
        g_scratchSize = size;
    }
    if (!g_genState && FAILED(dev->CreateStateBlock(D3DSBT_ALL, &g_genState)))
        return false;
    return true;
}

static bool Generatable(D3DFORMAT f)
{
    switch (f) {
    case D3DFMT_DXT1: case D3DFMT_DXT2: case D3DFMT_DXT3: case D3DFMT_DXT4: case D3DFMT_DXT5:
    case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_A4R4G4B4: case D3DFMT_R5G6B5:
    case D3DFMT_A1R5G5B5: case D3DFMT_X1R5G5B5: case D3DFMT_A8B8G8R8: case D3DFMT_X8B8G8R8:
        return true;
    default:
        return false;
    }
}

// The diffuse's normal map, made on the GPU one mip level at a time into the
// scratch target and read back into a managed texture (survives a Reset).
static IDirect3DTexture9* Generate(IDirect3DDevice9* dev, IDirect3DTexture9* src)
{
    D3DSURFACE_DESC sd;
    if (FAILED(src->GetLevelDesc(0, &sd)) || !Generatable(sd.Format) || (sd.Usage & D3DUSAGE_DEPTHSTENCIL))
        return NULL;
    UINT w = sd.Width, h = sd.Height;
    while (w > (UINT)g_set.maxSize || h > (UINT)g_set.maxSize) { w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1; }
    if (w < 8 || h < 8 || !EnsureGenObjects(dev))
        return NULL;
    UINT levels = 1;
    while ((w >> levels) >= 1 && (h >> levels) >= 1 && levels < 12) ++levels;
    IDirect3DTexture9* out = NULL;
    if (FAILED(dev->CreateTexture(w, h, levels, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &out, NULL)))
        return NULL;

    IDirect3DSurface9 *rt0 = NULL, *rt1 = NULL, *ds = NULL;
    dev->GetRenderTarget(0, &rt0);
    dev->GetRenderTarget(1, &rt1);
    dev->GetDepthStencilSurface(&ds);
    g_genState->Capture();
    dev->SetRenderTarget(0, g_scratchSurf);
    dev->SetRenderTarget(1, NULL);
    dev->SetDepthStencilSurface(NULL);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->SetSamplerState(0, D3DSAMP_MAXMIPLEVEL, 0);
    dev->SetSamplerState(0, D3DSAMP_MIPMAPLODBIAS, 0);
    dev->SetVertexDeclaration(g_decl);
    dev->SetVertexShader(g_vs);
    dev->SetPixelShader(g_psGen);
    dev->SetTexture(0, src);
    bool ok = true;
    for (UINT l = 0; l < levels && ok; ++l) {
        UINT lw = w >> l ? w >> l : 1, lh = h >> l ? h >> l : 1;
        D3DVIEWPORT9 vp = { 0, 0, lw, lh, 0, 1 };
        dev->SetViewport(&vp);
        float c[2][4] = {
            { 1.0f / lw, 1.0f / lh, log2f((float)sd.Width / lw), g_set.genStrength / (float)(1 << l) },
            { g_set.roughScale, 0, 0, 0 },
        };
        dev->SetPixelShaderConstantF(0, c[0], 2);
        static const float tri[3][4] = { { -1, -1, 0.5f, 1 }, { -1, 3, 0.5f, 1 }, { 3, -1, 0.5f, 1 } };
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(tri[0]));
        D3DLOCKED_RECT sr, dr;
        if (FAILED(dev->GetRenderTargetData(g_scratchSurf, g_readback)) ||
            FAILED(g_readback->LockRect(&sr, NULL, D3DLOCK_READONLY))) { ok = false; break; }
        if (SUCCEEDED(out->LockRect(l, &dr, NULL, 0))) {
            for (UINT y = 0; y < lh; ++y)
                memcpy((BYTE*)dr.pBits + y * dr.Pitch, (BYTE*)sr.pBits + y * sr.Pitch, lw * 4);
            out->UnlockRect(l);
        } else {
            ok = false;
        }
        g_readback->UnlockRect();
    }
    dev->SetTexture(0, NULL);
    dev->SetRenderTarget(0, rt0);
    dev->SetRenderTarget(1, rt1);
    dev->SetDepthStencilSurface(ds);
    g_genState->Apply();
    IDirect3DVertexShader9* vs = NULL;
    if (SUCCEEDED(dev->GetVertexShader(&vs))) { dev->SetVertexShader(vs); if (vs) vs->Release(); }
    IDirect3DPixelShader9* ps = NULL;
    if (SUCCEEDED(dev->GetPixelShader(&ps))) { dev->SetPixelShader(ps); if (ps) ps->Release(); }
    RELEASE(rt0); RELEASE(rt1); RELEASE(ds);
    if (!ok) RELEASE(out);
    return out;
}

// The normal map hung on a texture (AddRef'd; the caller releases), making it
// if this is the first time (within the frame's budget). NULL: none (yet).
static IDirect3DTexture9* MapFor(IDirect3DDevice9* dev, IDirect3DBaseTexture9* base, bool anyTexture)
{
    if (!base || base->GetType() != D3DRTYPE_TEXTURE)
        return NULL;
    IUnknown* u = NULL;
    DWORD sz = sizeof(u);
    if (SUCCEEDED(base->GetPrivateData(kGuidMap, &u, &sz)) && u) {
        if (u == (IUnknown*)g_none) { u->Release(); return NULL; }
        return (IDirect3DTexture9*)u;
    }
    char name[MAX_PATH + 8];
    DWORD ns = sizeof(name) - 1;
    bool named = SUCCEEDED(base->GetPrivateData(kGuidName, name, &ns)) && ns > 0;
    if (!named && !anyTexture) {
        // not a BLP (a terrain alpha map, a render target, a generated texture): never one
        base->SetPrivateData(kGuidMap, (IUnknown*)g_none, sizeof(IUnknown*), D3DSPD_IUNKNOWN);
        return NULL;
    }
    if (g_budget <= 0 || !g_none)
        return NULL;
    --g_budget;
    IDirect3DTexture9* map = NULL;
    if (g_set.loadFiles && named) {
        name[ns < sizeof(name) ? ns : sizeof(name) - 1] = 0;
        map = LoadMapFile(dev, name, base);
        if (map) ++g_nLoaded;
    }
    if (!map && g_set.generate) {
        map = Generate(dev, (IDirect3DTexture9*)base);
        if (map) ++g_nGenerated;
    }
    if (!map) ++g_nNone;
    base->SetPrivateData(kGuidMap, map ? (IUnknown*)map : (IUnknown*)g_none, sizeof(IUnknown*), D3DSPD_IUNKNOWN);
    return map;
}

// ============================================================ 3. shader patch
// Shader model 2 / 3 token streams (d3d9types.h).
static int   RegType(DWORD t) { return (int)(((t >> 28) & 7) | ((t >> 8) & 0x18)); }
static int   RegNum(DWORD t)  { return (int)(t & 0x7FF); }
static DWORD TypeBits(int type) { return ((DWORD)(type & 7) << 28) | ((DWORD)((type >> 3) & 3) << 11); }
static DWORD Dst(int type, int num, DWORD mask = 0xF, bool sat = false)
{
    return 0x80000000 | TypeBits(type) | (mask << 16) | (sat ? 0x00100000 : 0) | (DWORD)num;
}
static DWORD Src(int type, int num, DWORD swz = 0xE4, bool neg = false)
{
    return 0x80000000 | TypeBits(type) | (swz << 16) | (neg ? 0x01000000 : 0) | (DWORD)num;
}
static DWORD Ins(int op, int len) { return (DWORD)op | ((DWORD)len << 24); }
enum { kRT = 0, kRIn = 1, kRC = 2, kRTex = 3, kRColorOut = 8, kRSamp = 10 };
enum { kOpMov = 1, kOpAdd = 2, kOpMad = 4, kOpMul = 5, kOpRsq = 7, kOpMax = 11, kOpLrp = 0x12, kOpCall = 0x19,
       kOpCallNz = 0x1A, kOpLoop = 0x1B, kOpRet = 0x1C, kOpEndLoop = 0x1D, kOpLabel = 0x1E, kOpDcl = 0x1F,
       kOpRep = 0x26, kOpEndRep = 0x27, kOpIf = 0x28, kOpIfc = 0x29, kOpElse = 0x2A, kOpEndIf = 0x2B,
       kOpTexld = 0x42, kOpDef = 0x51, kOpDsx = 0x5B, kOpDsy = 0x5C };
static const DWORD kX = 0x00, kY = 0x55, kZ = 0xAA, kW = 0xFF;
static const int   kMapStage = 8;      // the map of texture stage K is bound at stage 8 + K (K < 8)

struct PsScan {
    DWORD ver;
    int   maxTemp;
    bool  constUsed[224];
    DWORD sampType[16];  // dcl type (2 = 2D, 3 = cube, 4 = volume), 0 = not declared
    bool  oC1, relConst, labels;
    UINT  end;            // index of the end token
};

static bool ScanPs(const DWORD* c, UINT words, PsScan& s)
{
    memset(&s, 0, sizeof(s));
    s.maxTemp = -1;
    s.ver = c[0];
    if (s.ver != 0xFFFF0300 && s.ver != 0xFFFF0200) return false;
    for (UINT i = 1; i < words;) {
        DWORD t = c[i];
        if (t == 0x0000FFFF) { s.end = i; return true; }
        DWORD op = t & 0xFFFF;
        if (op == 0xFFFE) { i += 1 + ((t >> 16) & 0x7FFF); continue; }
        UINT n = (t >> 24) & 0xF;
        if (i + n >= words) return false;
        if (op == kOpDcl) {
            if (n >= 2 && RegType(c[i + 2]) == kRSamp && RegNum(c[i + 2]) < 16)
                s.sampType[RegNum(c[i + 2])] = (c[i + 1] >> 27) & 0xF;
        } else if (op == kOpDef) {
            if (n >= 1 && RegType(c[i + 1]) == kRC && RegNum(c[i + 1]) < 224) s.constUsed[RegNum(c[i + 1])] = true;
        } else if (op != 0x30 && op != 0x2F) {
            if (op == kOpLabel || op == kOpCall || op == kOpCallNz) s.labels = true;
            for (UINT k = 1; k <= n; ++k) {
                DWORD tok = c[i + k];
                int ty = RegType(tok), num = RegNum(tok);
                if (ty == kRT && num > s.maxTemp) s.maxTemp = num;
                if (ty == kRC) {
                    if (num < 224) s.constUsed[num] = true;
                    if (tok & 0x2000) s.relConst = true;
                }
                if (ty == kRColorOut && num == 1) s.oC1 = true;
                if (tok & 0x2000) ++k;           // a relative address token follows
            }
        }
        i += 1 + n;
    }
    return false;
}

static DWORD FloatBits(float f) { DWORD d; memcpy(&d, &f, 4); return d; }

// A texture read the full variant follows: plain texld at the top level, from a
// 2D sampler K < 8, at an input register's coordinates.
static int LayerSampler(const DWORD* ins, const PsScan& s, bool v3)
{
    DWORD t = ins[0];
    if ((t & 0xFFFF) != kOpTexld || ((t >> 16) & 0xFF) != 0 || ((t >> 24) & 0xF) < 3) return -1;
    DWORD dst = ins[1], uv = ins[2], samp = ins[3];
    if (RegType(dst) != kRT || RegType(samp) != kRSamp) return -1;
    int k = RegNum(samp);
    int uvType = RegType(uv);
    if (k >= 8 || s.sampType[k] != 2 || ((uv >> 24) & 0xF) != 0 || (uv & 0x2000) ||
        !(v3 ? uvType == kRIn : uvType == kRTex))
        return -1;
    return k;
}

static bool IdentitySrc(DWORD tok) { return RegType(tok) == kRT && ((tok >> 16) & 0xFF) == 0xE4 &&
                                            ((tok >> 24) & 0xF) == 0 && !(tok & 0x2000); }

// full = false: the zero variant (oC1 = 0). full = true: the map variant, *mask
// = the texture stages whose maps it reads (at stage 8 + K). Returns the token
// count, 0 = can't.
//
// The full variant follows the texture reads through the shader: each layer
// read gets a "shadow" register holding that texture's slope along screen x / y
// (from its normal map at the same coordinates), gloss and 1; a mov copies the
// shadow, a lrp blends the shadows with the shader's own weight (the terrain's
// layers), anything else writing the register drops it. oC1 is the last blend,
// or else the read of stage 0 (or the first read): so terrain gets its layers'
// maps mixed as its colours are, and models / buildings their diffuse's map.
static UINT BuildPs(const DWORD* c, const PsScan& s, bool full, DWORD* out, UINT cap, DWORD* mask = NULL)
{
    bool v3 = s.ver == 0xFFFF0300;
    int maxConst = v3 ? 224 : 32, maxTemps = v3 ? 32 : 12;
    if (s.oC1 || s.relConst) return 0;
    int k[3] = { -1, -1, -1 }, nk = 0;
    for (int i = maxConst - 1; i >= 0 && nk < 3; --i)
        if (!s.constUsed[i]) k[nk++] = i;
    if (nk < 3) return 0;
    int k0 = k[0], k1 = k[1], k2 = k[2];
    if (mask) *mask = 0;
    UINT o = 0;
    if (!full) {
        if (s.end + 16 > cap) return 0;
        out[o++] = s.ver;
        out[o++] = Ins(kOpDef, 5); out[o++] = Dst(kRC, k0);
        out[o++] = 0; out[o++] = 0; out[o++] = 0; out[o++] = 0;
        memcpy(out + o, c + 1, (s.end - 1) * 4);
        o += s.end - 1;
        out[o++] = Ins(kOpMov, 2); out[o++] = Dst(kRColorOut, 1); out[o++] = Src(kRC, k0);
        out[o++] = 0x0000FFFF;
        return o;
    }

    if (!v3 || s.labels || s.maxTemp < 0) return 0;
    int B = s.maxTemp + 1;                       // shadow of rX = r(B + X)
    int S1 = 2 * B, S2 = S1 + 1, S3 = S1 + 2, S4 = S1 + 3, TOUT = S1 + 4;
    if (TOUT >= maxTemps) return 0;
    // which stages' maps it reads
    DWORD layers = 0;
    int depth = 0;
    for (UINT i = 1; i < s.end;) {
        DWORD t = c[i], op = t & 0xFFFF;
        if (op == 0xFFFE) { i += 1 + ((t >> 16) & 0x7FFF); continue; }
        UINT n = (t >> 24) & 0xF;
        if (op == kOpIf || op == kOpIfc || op == kOpLoop || op == kOpRep) ++depth;
        else if (op == kOpEndIf || op == kOpEndLoop || op == kOpEndRep) --depth;
        else if (depth == 0) {
            int kk = LayerSampler(c + i, s, v3);
            if (kk >= 0 && !s.sampType[kMapStage + kk]) layers |= 1u << kk;
        }
        i += 1 + n;
    }
    if (!layers) return 0;

    // header: version, the maps' samplers, the constants
    out[o++] = s.ver;
    for (int kk = 0; kk < 8; ++kk)
        if (layers & (1u << kk)) {
            out[o++] = Ins(kOpDcl, 2); out[o++] = 0x90000000; out[o++] = Dst(kRSamp, kMapStage + kk);
        }
    out[o++] = Ins(kOpDef, 5); out[o++] = Dst(kRC, k0);
    out[o++] = FloatBits(2.0f); out[o++] = FloatBits(-1.0f); out[o++] = FloatBits(0.25f); out[o++] = FloatBits(0.5f);
    out[o++] = Ins(kOpDef, 5); out[o++] = Dst(kRC, k1);
    out[o++] = FloatBits(0.09f); out[o++] = FloatBits(1e-12f); out[o++] = FloatBits(0.0f); out[o++] = FloatBits(1.0f);
    out[o++] = Ins(kOpDef, 5); out[o++] = Dst(kRC, k2);      // a texture without a map: flat, gloss 0.5
    out[o++] = FloatBits(0.0f); out[o++] = FloatBits(0.0f); out[o++] = FloatBits(0.5f); out[o++] = FloatBits(1.0f);

    bool shadow[32] = {};
    bool outSet = false, outFromBlend = false;
    int outStage = -1;
    depth = 0;
    for (UINT i = 1; i < s.end;) {
        DWORD t = c[i], op = t & 0xFFFF;
        UINT n = (op == 0xFFFE) ? ((t >> 16) & 0x7FFF) : ((t >> 24) & 0xF);
        if (o + n + 120 > cap) return 0;
        DWORD* p = out + o;
        UINT q = 0;
        int writes = -1;                         // the temp this instruction writes (conservatively)
        if (op != 0xFFFE && op != kOpDcl && op != kOpDef && n >= 1 && RegType(c[i + 1]) == kRT)
            writes = RegNum(c[i + 1]);
        if (op == kOpIf || op == kOpIfc || op == kOpLoop || op == kOpRep) {
            ++depth;
            writes = -1;
        } else if (op == kOpEndIf || op == kOpEndLoop || op == kOpEndRep || op == kOpElse) {
            if (op != kOpElse) --depth;
            writes = -1;
        } else if (depth == 0 && op != 0xFFFE) {
            int kk = LayerSampler(c + i, s, v3);
            if (kk >= 0 && (layers & (1u << kk)) && writes >= 0) {
                int D = B + writes;
                DWORD uv = c[i + 2];
                // texld S1, uv, s(8+K); n.xy = 2 tex - 1
                p[q++] = Ins(kOpTexld, 3); p[q++] = Dst(kRT, S1); p[q++] = uv; p[q++] = Src(kRSamp, kMapStage + kk);
                p[q++] = Ins(kOpMad, 4); p[q++] = Dst(kRT, S1, 0x3); p[q++] = Src(kRT, S1);
                p[q++] = Src(kRC, k0, kX); p[q++] = Src(kRC, k0, kY);
                p[q++] = Ins(kOpDsx, 2); p[q++] = Dst(kRT, S2, 0x3); p[q++] = uv;
                p[q++] = Ins(kOpDsy, 2); p[q++] = Dst(kRT, S3, 0x3); p[q++] = uv;
                // S4.x = 1 / max(sqrt(1 - x^2 - y^2), 0.3)
                p[q++] = Ins(kOpMul, 3); p[q++] = Dst(kRT, S4, 0x1); p[q++] = Src(kRT, S1, kX); p[q++] = Src(kRT, S1, kX);
                p[q++] = Ins(kOpMad, 4); p[q++] = Dst(kRT, S4, 0x1); p[q++] = Src(kRT, S1, kY);
                p[q++] = Src(kRT, S1, kY); p[q++] = Src(kRT, S4, kX);
                p[q++] = Ins(kOpAdd, 3); p[q++] = Dst(kRT, S4, 0x1); p[q++] = Src(kRC, k1, kW);
                p[q++] = Src(kRT, S4, kX, true);
                p[q++] = Ins(kOpMax, 3); p[q++] = Dst(kRT, S4, 0x1); p[q++] = Src(kRT, S4, kX); p[q++] = Src(kRC, k1, kX);
                p[q++] = Ins(kOpRsq, 2); p[q++] = Dst(kRT, S4, 0x1); p[q++] = Src(kRT, S4, kX);
                // S1.xy = slope = -n.xy / n.z
                p[q++] = Ins(kOpMul, 3); p[q++] = Dst(kRT, S1, 0x3); p[q++] = Src(kRT, S1);
                p[q++] = Src(kRT, S4, kX, true);
                // S2.xy, S3.xy: the coordinates' screen steps, normalised
                for (int r = 0; r < 2; ++r) {
                    int R = r ? S3 : S2;
                    DWORD m = r ? 0x4 : 0x2, sw = r ? kZ : kY;
                    p[q++] = Ins(kOpMul, 3); p[q++] = Dst(kRT, S4, m); p[q++] = Src(kRT, R, kX); p[q++] = Src(kRT, R, kX);
                    p[q++] = Ins(kOpMad, 4); p[q++] = Dst(kRT, S4, m); p[q++] = Src(kRT, R, kY);
                    p[q++] = Src(kRT, R, kY); p[q++] = Src(kRT, S4, sw);
                    p[q++] = Ins(kOpMax, 3); p[q++] = Dst(kRT, S4, m); p[q++] = Src(kRT, S4, sw); p[q++] = Src(kRC, k1, kY);
                    p[q++] = Ins(kOpRsq, 2); p[q++] = Dst(kRT, S4, m); p[q++] = Src(kRT, S4, sw);
                    p[q++] = Ins(kOpMul, 3); p[q++] = Dst(kRT, R, 0x3); p[q++] = Src(kRT, R); p[q++] = Src(kRT, S4, sw);
                }
                // shadow = (slope . step x, slope . step y, gloss, 1)
                p[q++] = Ins(kOpMul, 3); p[q++] = Dst(kRT, D, 0x1); p[q++] = Src(kRT, S1, kX); p[q++] = Src(kRT, S2, kX);
                p[q++] = Ins(kOpMad, 4); p[q++] = Dst(kRT, D, 0x1); p[q++] = Src(kRT, S1, kY);
                p[q++] = Src(kRT, S2, kY); p[q++] = Src(kRT, D, kX);
                p[q++] = Ins(kOpMul, 3); p[q++] = Dst(kRT, D, 0x2); p[q++] = Src(kRT, S1, kX); p[q++] = Src(kRT, S3, kX);
                p[q++] = Ins(kOpMad, 4); p[q++] = Dst(kRT, D, 0x2); p[q++] = Src(kRT, S1, kY);
                p[q++] = Src(kRT, S3, kY); p[q++] = Src(kRT, D, kY);
                p[q++] = Ins(kOpMov, 2); p[q++] = Dst(kRT, D, 0x4); p[q++] = Src(kRT, S1, kW);
                p[q++] = Ins(kOpMov, 2); p[q++] = Dst(kRT, D, 0x8); p[q++] = Src(kRC, k1, kW);
                if (!outSet || (!outFromBlend && kk == 0 && outStage != 0)) {
                    p[q++] = Ins(kOpMov, 2); p[q++] = Dst(kRT, TOUT); p[q++] = Src(kRT, D);
                    outSet = true;
                    outStage = kk;
                }
                writes = -2;                     // shadowed after this instruction
            } else if (op == kOpMov && writes >= 0 && n == 2 && ((c[i + 1] >> 16) & 0xF) == 0xF &&
                       !(c[i + 1] & 0x00F00000) && IdentitySrc(c[i + 2]) && shadow[RegNum(c[i + 2])]) {
                p[q++] = Ins(kOpMov, 2); p[q++] = Dst(kRT, B + writes); p[q++] = Src(kRT, B + RegNum(c[i + 2]));
                shadow[writes] = true;
                writes = -2;
            } else if (op == kOpLrp && writes >= 0 && n == 4 && !(c[i + 2] & 0x2000) && IdentitySrc(c[i + 3]) &&
                       IdentitySrc(c[i + 4]) && (shadow[RegNum(c[i + 3])] || shadow[RegNum(c[i + 4])])) {
                int a = RegNum(c[i + 3]), b = RegNum(c[i + 4]), D = B + writes;
                p[q++] = Ins(kOpLrp, 4); p[q++] = Dst(kRT, D); p[q++] = c[i + 2];
                p[q++] = shadow[a] ? Src(kRT, B + a) : Src(kRC, k2);
                p[q++] = shadow[b] ? Src(kRT, B + b) : Src(kRC, k2);
                p[q++] = Ins(kOpMov, 2); p[q++] = Dst(kRT, TOUT); p[q++] = Src(kRT, D);
                outSet = outFromBlend = true;
                shadow[writes] = true;
                writes = -2;
            }
        }
        o += q;
        memcpy(out + o, c + i, (1 + n) * 4);
        o += 1 + n;
        if (writes >= 0 && writes < 32) shadow[writes] = false;
        else if (writes == -2) {
            int w = RegNum(c[i + 1]);
            if (w < 32) shadow[w] = true;
        }
        i += 1 + n;
    }
    if (!outSet) return 0;
    if (o + 20 > cap) return 0;
    // oC1 = (saturate(slope * 0.25 + 0.5), gloss, 1)
    out[o++] = Ins(kOpMad, 4); out[o++] = Dst(kRT, S4, 0x3, true); out[o++] = Src(kRT, TOUT);
    out[o++] = Src(kRC, k0, kZ); out[o++] = Src(kRC, k0, kW);
    out[o++] = Ins(kOpMov, 2); out[o++] = Dst(kRT, S4, 0x4); out[o++] = Src(kRT, TOUT, kZ);
    out[o++] = Ins(kOpMov, 2); out[o++] = Dst(kRT, S4, 0x8); out[o++] = Src(kRC, k1, kW);
    out[o++] = Ins(kOpMov, 2); out[o++] = Dst(kRColorOut, 1); out[o++] = Src(kRT, S4);
    out[o++] = 0x0000FFFF;
    if (mask) *mask = layers;
    return o;
}

struct PsEntry { IDirect3DPixelShader9* orig; IDirect3DPixelShader9* full; IDirect3DPixelShader9* zero; DWORD layers; };
static const int kPsCache = 2048;
static PsEntry g_ps[kPsCache];
static int     g_psCount = 0;
static DWORD   g_codeBuf[16384], g_outBuf[16384 + 4096];

static void DropShaders()
{
    for (int i = 0; i < kPsCache; ++i) {
        RELEASE(g_ps[i].orig); RELEASE(g_ps[i].full); RELEASE(g_ps[i].zero);
    }
    g_psCount = 0;
}

static PsEntry* PatchedFor(IDirect3DDevice9* dev, IDirect3DPixelShader9* ps)
{
    DWORD hsh = ((DWORD)ps >> 4) * 2654435761u;
    for (int probe = 0; probe < 16; ++probe) {
        PsEntry& e = g_ps[(hsh + probe) & (kPsCache - 1)];
        if (e.orig == ps) return &e;
        if (e.orig) continue;
        if (g_psCount >= kPsCache * 3 / 4) return NULL;
        // new: patch both variants
        UINT size = 0;
        if (FAILED(ps->GetFunction(NULL, &size)) || !size || size > sizeof(g_codeBuf) ||
            FAILED(ps->GetFunction(g_codeBuf, &size)))
            return NULL;
        e.orig = ps;
        ps->AddRef();                    // the pointer stays this shader's
        ++g_psCount;
        PsScan s;
        if (!ScanPs(g_codeBuf, size / 4, s)) { ++g_nPsBad; return &e; }
        if (s.ver == 0xFFFF0300) ++g_nPs3; else ++g_nPs2;
        DWORD layers = 0;
        UINT n = BuildPs(g_codeBuf, s, true, g_outBuf, sizeof(g_outBuf) / 4, &layers);
        if (n && SUCCEEDED(dev->CreatePixelShader(g_outBuf, &e.full))) {
            e.layers = layers;
            ++g_nPsFull;
            if (layers & ~1u) ++g_nPsLayered;
        }
        n = BuildPs(g_codeBuf, s, false, g_outBuf, sizeof(g_outBuf) / 4);
        if (n && SUCCEEDED(dev->CreatePixelShader(g_outBuf, &e.zero))) ++g_nPsZero;
        if (!e.zero) ++g_nPsBad;
        return &e;
    }
    return NULL;
}

// ============================================================ 4. per draw
static void ReleaseDefault()
{
    RELEASE(g_gbSurf); RELEASE(g_gbTex); g_gbW = g_gbH = 0;
    RELEASE(g_scratchSurf); RELEASE(g_scratch); g_scratchSize = 0;
    RELEASE(g_genState);
}

static HRESULT __stdcall ResetHook(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
{
    if (dev == g_dev) ReleaseDefault();
    return g_realReset(dev, pp);
}

static HRESULT __stdcall PresentHook(IDirect3DDevice9* dev, const RECT* a, const RECT* b, HWND w, const RGNDATA* r)
{
    if (dev == g_dev) {
        g_newFrame = true;
        g_afterWorld = false;
        g_gbClear = false;
        g_budget = g_set.perFrame;
        ++g_frames;
    }
    return g_realPresent(dev, a, b, w, r);
}

static bool HookSlot(IDirect3DDevice9* dev, int slot, void* hook, void** real)
{
    void** p = &(*(void***)dev)[slot];
    if (*p == hook) return true;
    DWORD old = 0;
    if (!VirtualProtect(p, sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return false;
    *real = *p;
    *p = hook;
    VirtualProtect(p, sizeof(void*), old, &old);
    return true;
}

static bool UseDevice(IDirect3DDevice9* dev)
{
    if (dev == g_dev) return true;
    // a new device: everything of the old one is gone with it
    memset(g_ps, 0, sizeof(g_ps)); g_psCount = 0;
    g_gbTex = NULL; g_gbSurf = NULL; g_gbW = g_gbH = 0; g_none = NULL; g_flat = NULL; g_scratch = NULL; g_scratchSurf = NULL;
    g_readback = NULL; g_scratchSize = 0; g_decl = NULL; g_vs = NULL; g_psGen = NULL; g_genState = NULL;
    D3DCAPS9 caps;
    if (FAILED(dev->GetDeviceCaps(&caps)) || caps.NumSimultaneousRTs < 2 ||
        caps.PixelShaderVersion < D3DPS_VERSION(3, 0)) {
        Log("the device has no second render target or no shader model 3: texture normal maps off");
        g_failed = true;
        return false;
    }
    if (!HookSlot(dev, kVtReset, (void*)&ResetHook, (void**)&g_realReset) ||
        !HookSlot(dev, kVtPresent, (void*)&PresentHook, (void**)&g_realPresent)) {
        g_failed = true;
        return false;
    }
    D3DLOCKED_RECT lr;
    if (FAILED(dev->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_none, NULL)) ||
        FAILED(dev->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_flat, NULL)) ||
        FAILED(g_flat->LockRect(0, &lr, NULL, 0))) {
        g_failed = true;
        return false;
    }
    *(DWORD*)lr.pBits = 0x80808080;      // n = (0, 0, 1), gloss 0.5
    g_flat->UnlockRect(0);
    g_indepMask = (caps.PrimitiveMiscCaps & D3DPMISCCAPS_INDEPENDENTWRITEMASKS) != 0;
    g_indepDepth = (caps.PrimitiveMiscCaps & D3DPMISCCAPS_MRTINDEPENDENTBITDEPTHS) != 0;
    g_dev = dev;
    return true;
}

static bool Is32Bit(D3DFORMAT f)
{
    return f == D3DFMT_A8R8G8B8 || f == D3DFMT_X8R8G8B8 || f == D3DFMT_A8B8G8R8 || f == D3DFMT_X8B8G8R8 ||
           f == D3DFMT_A2R10G10B10 || f == D3DFMT_A2B10G10R10;
}

static bool EnsureGBuffer(IDirect3DDevice9* dev, UINT w, UINT h)
{
    if (g_gbTex && (g_gbW != w || g_gbH != h)) { RELEASE(g_gbSurf); RELEASE(g_gbTex); }
    if (!g_gbTex) {
        if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_gbTex,
                                      NULL)) ||
            FAILED(g_gbTex->GetSurfaceLevel(0, &g_gbSurf))) {
            RELEASE(g_gbTex);
            Log("no %ux%u G-buffer: texture normal maps off", w, h);
            g_failed = true;
            return false;
        }
        g_gbW = w; g_gbH = h;
        g_gbClear = false;
    }
    if (!g_gbClear) {
        dev->ColorFill(g_gbSurf, NULL, 0);
        g_gbClear = true;
    }
    return true;
}

struct Saved {
    bool active;
    IDirect3DPixelShader9* ps;
    DWORD layers;                         // the stages whose maps are bound at 8 + K
    IDirect3DBaseTexture9* tex[8];
    DWORD ss[8][6];
    DWORD mask1;
};
static Saved g_saved;
static const D3DSAMPLERSTATETYPE kSs[6] = { D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER, D3DSAMP_ADDRESSU,
                                            D3DSAMP_ADDRESSV, D3DSAMP_SRGBTEXTURE };

// A character, creature or something they wear or hold: the draw's diffuse
// (stage 0) is a BLP under Creature\, Character\ or Item\, or not a BLP at all
// (the game composites a player's or NPC's skin, face, hair and clothes into a
// texture of its own). Only trusted while the names hook works.
static bool StartsWithDir(const char* s, const char* dir)
{
    while (*s == '\\' || *s == '/') ++s;
    size_t n = strlen(dir);
    if (_strnicmp(s, dir, n) != 0) return false;
    return s[n] == '\\' || s[n] == '/';
}

static bool IsUnitTexture(IDirect3DDevice9* dev)
{
    if (!g_namesOk) return false;
    IDirect3DBaseTexture9* t = NULL;
    if (FAILED(dev->GetTexture(0, &t)) || !t) return false;
    bool unit = false;
    if (t->GetType() == D3DRTYPE_TEXTURE) {
        char name[MAX_PATH + 8];
        DWORD ns = sizeof(name) - 1;
        if (SUCCEEDED(t->GetPrivateData(kGuidName, name, &ns)) && ns > 0) {
            name[ns < sizeof(name) ? ns : sizeof(name) - 1] = 0;
            unit = StartsWithDir(name, "Creature") || StartsWithDir(name, "Character") ||
                   StartsWithDir(name, "Item");
        } else {
            unit = true;
        }
    }
    t->Release();
    return unit;
}

static bool BeforeDraw(IDirect3DDevice9* dev)
{
    DWORD v = 0, mask = 0;
    dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &v); if (v) return false;
    dev->GetRenderState(D3DRS_ZENABLE, &v); if (!v) return false;
    dev->GetRenderState(D3DRS_COLORWRITEENABLE, &mask); if (!(mask & 7)) return false;
    IDirect3DPixelShader9* ps = NULL;
    if (FAILED(dev->GetPixelShader(&ps)) || !ps) return false;
    ps->Release();                       // the device still holds it
    IDirect3DSurface9* rt = NULL;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return false;
    D3DSURFACE_DESC rd;
    rt->GetDesc(&rd);
    bool world = RenderScale_IsWorldTarget(dev, rt);
    rt->Release();
    if (!world) return false;
    IDirect3DSurface9* ds = NULL;
    if (FAILED(dev->GetDepthStencilSurface(&ds)) || !ds) return false;
    D3DSURFACE_DESC dd;
    ds->GetDesc(&dd);
    ds->Release();
    if (dd.Format != kIntz || dd.Width != rd.Width || dd.Height != rd.Height) return false;
    if (rd.MultiSampleType != D3DMULTISAMPLE_NONE) return false;
    if (!UseDevice(dev)) return false;
    if (!g_indepDepth && !Is32Bit(rd.Format)) return false;
    if (!g_indepMask && (mask & 0xF) != 0xF) return false;   // RT1 would lose its "written" alpha
    PsEntry* e = PatchedFor(dev, ps);
    if (!e || !e->zero) return false;
    if (!EnsureGBuffer(dev, rd.Width, rd.Height)) return false;

    // the maps of the textures the full variant reads (a layer without one: flat)
    IDirect3DTexture9* maps[8] = {};
    int found = 0;
    if (e->full && !g_set.unitBumps && IsUnitTexture(dev)) {
        found = 1;                       // every layer flat: no bumps, and no screen-space detail
        ++g_nUnitFlat;
    } else if (e->full) {
        for (int k = 0; k < 8; ++k) {
            if (!(e->layers & (1u << k))) continue;
            IDirect3DBaseTexture9* t = NULL;
            if (SUCCEEDED(dev->GetTexture(k, &t)) && t) {
                maps[k] = MapFor(dev, t, k == 0 && !g_namesOk);
                t->Release();
                if (maps[k]) ++found;
            }
        }
    }
    g_saved.ps = ps;
    g_saved.layers = found ? e->layers : 0;
    if (found) {
        for (int k = 0; k < 8; ++k) {
            if (!(e->layers & (1u << k))) continue;
            int st = kMapStage + k;
            dev->GetTexture(st, &g_saved.tex[k]);
            for (int i = 0; i < 6; ++i) dev->GetSamplerState(st, kSs[i], &g_saved.ss[k][i]);
            DWORD au = D3DTADDRESS_WRAP, av = D3DTADDRESS_WRAP;
            dev->GetSamplerState(k, D3DSAMP_ADDRESSU, &au);
            dev->GetSamplerState(k, D3DSAMP_ADDRESSV, &av);
            dev->SetTexture(st, maps[k] ? maps[k] : g_flat);
            if (maps[k]) maps[k]->Release();   // the device holds it while bound; the diffuse keeps it
            dev->SetSamplerState(st, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
            dev->SetSamplerState(st, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
            dev->SetSamplerState(st, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
            dev->SetSamplerState(st, D3DSAMP_ADDRESSU, au);
            dev->SetSamplerState(st, D3DSAMP_ADDRESSV, av);
            dev->SetSamplerState(st, D3DSAMP_SRGBTEXTURE, FALSE);
        }
        ++g_nFull;
        if (e->layers & ~1u) ++g_nLayered;
    } else {
        ++g_nZero;
    }
    if (g_indepMask) {
        dev->GetRenderState(D3DRS_COLORWRITEENABLE1, &g_saved.mask1);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE1, 0xF);
    }
    dev->SetRenderTarget(1, g_gbSurf);
    dev->SetPixelShader(found ? e->full : e->zero);
    g_saved.active = true;
    return true;
}

bool NormalMaps_BeforeDraw(IDirect3DDevice9* dev)
{
    if (!g_set.on || g_failed || g_afterWorld || !dev) return false;
    __try {
        return BeforeDraw(dev);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
        Log("fault 0x%08lX before a draw: texture normal maps off for this session", GetExceptionCode());
        return false;
    }
}

void NormalMaps_AfterDraw(IDirect3DDevice9* dev)
{
    if (!g_saved.active) return;
    g_saved.active = false;
    __try {
        dev->SetRenderTarget(1, NULL);
        if (g_indepMask) dev->SetRenderState(D3DRS_COLORWRITEENABLE1, g_saved.mask1);
        dev->SetPixelShader(g_saved.ps);
        for (int k = 0; k < 8; ++k) {
            if (!(g_saved.layers & (1u << k))) continue;
            int st = kMapStage + k;
            dev->SetTexture(st, g_saved.tex[k]);
            if (g_saved.tex[k]) g_saved.tex[k]->Release();
            g_saved.tex[k] = NULL;
            for (int i = 0; i < 6; ++i) dev->SetSamplerState(st, kSs[i], g_saved.ss[k][i]);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
    }
}

IDirect3DTexture9* NormalMaps_GBuffer(UINT w, UINT h)
{
    if (!g_set.on || g_failed || !g_gbTex || !g_gbClear || g_gbW != w || g_gbH != h) return NULL;
    return g_gbTex;
}

IDirect3DTexture9* NormalMaps_GBufferInfo(UINT w, UINT h, float c[4])
{
    IDirect3DTexture9* t = NormalMaps_GBuffer(w, h);
    float range = g_set.fadeEnd - g_set.fadeStart;
    c[0] = t ? 1.0f : 0.0f;
    c[1] = g_set.mapScale;
    c[2] = g_set.fadeStart;
    c[3] = 1.0f / (range > 1.0f ? range : 1.0f);
    return t;
}

void NormalMaps_EndWorld()
{
    g_afterWorld = true;
    static DWORD lastLog = 0;
    if (g_set.on && !g_failed && g_frames - lastLog >= 3600) {
        lastLog = g_frames;
        Log("frame %lu: textures named %u; maps loaded %u, generated %u, none %u; world draws with maps %u "
            "(layered %u), without %u; shaders ps_3_0 %u / ps_2_0 %u, patched full %u (layered %u) / zero %u, "
            "not patchable %u; unit draws kept flat %u", g_frames, g_nTagged, g_nLoaded, g_nGenerated, g_nNone,
            g_nFull, g_nLayered, g_nZero, g_nPs3, g_nPs2, g_nPsFull, g_nPsLayered, g_nPsZero, g_nPsBad, g_nUnitFlat);
    }
}

void NormalMaps_Configure(const NormalMapSettings& s)
{
    bool was = g_set.on;
    g_set = s;
    if (g_set.maxSize < 16) g_set.maxSize = 16;
    if (g_set.maxSize > 512) g_set.maxSize = 512;
    if (g_set.perFrame < 0) g_set.perFrame = 0;
    if (was != g_set.on)
        Log("texture normal maps %s", g_set.on ? "on" : "off");
}

// ------------------------------------------------------------------- install
void NormalMaps_Install(const char* dir)
{
    if (g_installed) return;
    g_installed = true;
    strcpy_s(g_dir, sizeof(g_dir), dir ? dir : "");
    g_fileOk = Sig(kSFileOpen, kSFileOpenSig, sizeof(kSFileOpenSig), "SFile::OpenFileEx") &&
               Sig(kSFileRead, kSFileReadSig, sizeof(kSFileReadSig), "SFile::ReadFile") &&
               Sig(kSFileClose, kSFileCloseSig, sizeof(kSFileCloseSig), "SFile::CloseFile");
    bool sites = Sig(kTexCreate, kTexCreateSig, sizeof(kTexCreateSig), "D3D texture create");
    for (int i = 0; i < kSites && sites; ++i)
        if (CallTarget(kTexCreateSites[i]) != kTexCreate) {
            Log("0x%08X does not call the texture create (another mod?)", kTexCreateSites[i]);
            sites = false;
        }
    if (sites)
        for (int i = 0; i < kSites; ++i)
            if (!WriteCall(kTexCreateSites[i], (void*)&TexCreateHook)) { sites = false; break; }
    g_namesOk = sites;
    Log("installed: texture names %s, game files %s", g_namesOk ? "on" : "OFF (maps are only generated)",
        g_fileOk ? "on" : "OFF");
}
