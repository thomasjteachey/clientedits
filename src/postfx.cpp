// postfx.cpp - the post-world image pass for the 3.3.5a world: bloom, auto
// exposure, colour grading and a filmic curve, then edge anti-aliasing and
// sharpening (the WoW Forever client's post-process AA and "image-based
// sharpening", rebuilt as our own pass; postfx_shaders.hlsl). [PostFX].
//
// GRADING HALF (before the AA; each part its own switch, see SWITCH)
//   bloom          full frame -> half size, over a soft threshold, then a dual-
//                  filter chain down to 1/32 and back up, each level added
//                  onto the one below (A16B16G16R16F where the card can filter
//                  and blend it, else A8R8G8B8). Unreal-style wide glow.
//   auto exposure  log luminance of the frame at 32x32 -> 1x1 (centre-weighted),
//                  and an "adapted" 1x1 that follows it (slower into the dark).
//                  The frame is scaled by (now / adapted)^strength: transient
//                  only, so a settled scene looks as the zone was lit.
//   colour grade   split toning from the zone's own light colours (ambient into
//                  the shadows, sun into the lit areas: 0xD38BD4 / 0xD38BD8, as
//                  lighting.cpp reads them) plus a little vibrance.
//   tone curve     a soft shoulder over the knee (bloom/exposure past white roll
//                  off and drift to white) and a contrast sigmoid around grey.
//   brightness and   the player's two sliders, applied last on the finished
//   contrast         picture: +-0.25 offset and 0.5x..1.5x around mid grey.
//   All of it is one full-screen draw (PS_Grade) into a second frame copy that
//   the AA pass reads, or straight into the back buffer when the AA half is off.
//
// WHAT IT DOES
//   Once a frame, when the world is finished (after the client's full-screen
//   glow / death / nether effects) and before the UI is drawn: copy render
//   target 0 into a texture (StretchRect; a multisampled target resolves), then
//   one full-screen draw back over it that
//     - anti-aliases luma edges (find the edge, walk along it to the end of the
//       stair step, take that share of the colour across the edge);
//     - sharpens everything else with an unsharp mask clamped to the
//       neighbours' range, so it cannot overshoot into halos.
//   The UI is drawn afterwards, untouched: text and icons are never blurred.
//
// RENDER SCALE ([PostFX] RenderScale, 50..100; renderscale.cpp)
//   Below 100 the world was drawn into smaller targets: the passes above run on
//   that picture (without their sharpen), the real targets are put back, and
//   FSR 1.0 brings it up to the back buffer: EASU into a full-size texture,
//   then RCAS in place of our sharpen (Sharpen off: EASU alone). The outline's
//   line is drawn after, at full size.
//
// SWITCH
//   It follows the Video > Effects "Centurion graphics" box (the
//   centurionGraphics CVar that lighting.cpp registers), polled every 250 ms;
//   before that CVar exists, [Lighting] Enabled. Centurion graphics needs
//   Multisampling off, so this is the anti-aliasing that goes with it. Each part
//   has its own [PostFX] key, set from Video > Effects > Centurion Graphics
//   (gfxoptions.cpp writes the page's CVars to them; re-read when the ini
//   changes): AntiAlias, Sharpen, SharpenAmount, ToneMap, ColorGrade, Bloom,
//   BloomAmount, AutoExposure, Brightness, UserContrast, Outline (outline.inl), RenderScale; tuning keys under
//   ReadSettings. On a multisampled back buffer the AA half
//   stays off (the hardware already did it); sharpening still runs.
//   [PostFX] Hooks = 0 leaves the call site alone.
//
// WOW.EXE 3.3.5a 12340 ADDRESSES (read statically 2026-12-19)
//   0x004F9281  `call 0x8C1010` at the end of the world orchestrator 0x4F8EA0
//               (after the viewport restore 0x681F60 at 0x4F9279; the next call,
//               0x747AE0, only clears a flag on a list). 0x8C1010 draws the
//               full-screen world effects ([0xD45774]+0x30 enabled, the effect
//               object [0xD45780] vtable +4 "active" / +8 "render") and puts the
//               viewport back to the whole target. Re-pointed to WorldEndHook:
//               the original, then our pass. The other caller of 0x8C1010
//               (0x4E621E) is left alone. Lumenveil (retired) patched this same
//               site; if anything else has, the call target check fails and the
//               pass stays off.
//   [0xC5DF88]+0x397C  the IDirect3DDevice9* (as lighting.cpp).
//   0x00767460  CVar lookup cdecl(name) -> CVar*, +0x28 the value string.
//
// D3D9 HOOKS
//   Reset (slot 16) is chained, not replaced: the slot's current entry
//   (lighting.cpp's ResetHook when that runs) is kept and called after our
//   pool-DEFAULT objects are released. Our pass's calls go through whatever
//   other hooks sit on the device (lighting.cpp's SetVertexShader / render
//   state / viewport / pixel-shader hooks see them, as they see the client's);
//   after the state block puts the device back, the vertex and pixel shaders
//   are set again through those hooks so their trackers match the device.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "postfx.h"
#include "framecheck.h"
#include "postfx_shaders.h"
#include "gfxoptions.h"
#include "renderscale.h"
#include "lighting.h"
#include "sky.h"


// ------------------------------------------------------------------ client ABI
static const DWORD kSiteWorldEnd     = 0x004F9281;
static const DWORD kWorldEffects     = 0x008C1010;
static const BYTE  kWorldEffectsSig[] = { 0x55, 0x8B, 0xEC, 0xA1, 0x74, 0x57, 0xD4, 0x00 };
static const DWORD kGxDevicePtr      = 0x00C5DF88;
static const DWORD kGx_D3DDevice     = 0x397C;
static const DWORD kCVarLookup       = 0x00767460;
static const BYTE  kCVarLookupSig[]  = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x85, 0xC0 };
static const int   kCVarValue        = 0x28;
static const char  kCVarName[]       = "centurionGraphics";
static const int   kVtReset          = 16;     // IDirect3DDevice9
static const DWORD kAmbientColorAt   = 0x00D38BD4; // the current ambient / direct light colour (D3DCOLOR),
static const DWORD kDirectColorAt    = 0x00D38BD8; // as lighting.cpp reads them
static const int   kBloomLevels      = 5;      // 1/2 .. 1/32

typedef void*   (__cdecl*  CVarLookup_t)(const char* name);
typedef HRESULT (__stdcall* Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

// ------------------------------------------------------------------ settings
static int   g_hooks        = 1;
static int   g_enabled      = 0;       // [Lighting] Enabled until the CVar is there
static int   g_aa           = 1;
static int   g_sharpen      = 1;
static float g_sharpenAmount = 0.6f;   // unsharp gain (clamped, so no halos)
static float g_edgeMin      = 0.05f;   // luma contrast below which nothing is an edge
static float g_subpix       = 0.75f;   // share of the lone-pixel low-pass
static int   g_tone         = 1;       // the filmic curve
static int   g_grade        = 1;       // split toning from the zone's light
static int   g_bloom        = 1;
static int   g_exposure     = 1;
static int   g_outline      = 1;       // the line around target and mouseover (outline.inl)
static float g_brightness   = 50.0f;   // the page's sliders, 0..100, 50 = as drawn
static float g_userContrast = 50.0f;
static float g_renderScale  = 100.0f;  // percent; 100 = off
static bool  g_scaleReady   = false;   // renderscale.cpp's client hooks are in
static float g_bloomAmount  = 0.5f;    // the page's slider (0..1.5)
static float g_bloomThresh  = 0.55f;   // linear brightness where bloom starts
static float g_bloomKnee    = 0.25f;
static float g_gradeAmount  = 0.35f;   // how far toward the light's tint
static float g_contrast     = 1.12f;   // sigmoid power (1 = none)
static float g_shoulder     = 0.8f;    // linear value where the roll-off starts
static float g_expStrength  = 0.5f;    // (now / adapted)^this
static float g_expMin       = 0.55f;   // exposure range while adapting
static float g_expMax       = 1.8f;
// Auto exposure may brighten a dark frame up to ExposureMax; at night with
// darker nights on (sky.cpp) the ceiling comes down toward 1, so the eye does
// not simply adapt the night back to day brightness.
static float ExposureCeiling()
{
    float n = Sky_NightDarkness();
    if (!(n > 0.0f)) return g_expMax;
    if (n > 1.0f) n = 1.0f;
    return g_expMax + (1.0f - g_expMax) * n;
}
static float g_expDarkSec   = 1.2f;    // time constant into the dark
static float g_expBrightSec = 0.5f;    // and into the light
static char  g_dir[MAX_PATH];
static char  g_ini[MAX_PATH];
static FILETIME g_iniTime;

// ------------------------------------------------------------------ state
static bool  g_installed = false;
static bool  g_failed    = false;      // a fault: off for the session
static bool  g_active    = false;
static bool  g_cvarOk    = false;
static DWORD g_nextPoll  = 0;
static DWORD g_nextIni   = 0;
static bool  g_saidPure  = false;
static bool  g_saidRun   = false;

static IDirect3DDevice9*            g_dev   = NULL;
static IDirect3DTexture9*           g_tex   = NULL;   // the frame copy
static IDirect3DSurface9*           g_surf  = NULL;
static UINT                         g_w = 0, g_h = 0;
static D3DFORMAT                    g_fmt   = D3DFMT_UNKNOWN;
static IDirect3DStateBlock9*        g_state = NULL;
static IDirect3DVertexDeclaration9* g_decl  = NULL;
static IDirect3DVertexShader9*      g_vs    = NULL;
static IDirect3DPixelShader9*       g_ps    = NULL;   // AA + sharpen
static IDirect3DTexture9*           g_tex2  = NULL;   // the graded frame (when the AA pass follows)
static IDirect3DSurface9*           g_surf2 = NULL;
static IDirect3DTexture9*           g_bl[kBloomLevels];
static IDirect3DSurface9*           g_blS[kBloomLevels];
static UINT                         g_blW[kBloomLevels], g_blH[kBloomLevels];
static int                          g_blN = 0;          // levels made (0 = none)
static D3DFORMAT                    g_blFmt = D3DFMT_UNKNOWN;
static IDirect3DTexture9*           g_lum   = NULL;     // 32x32 log luminance
static IDirect3DSurface9*           g_lumS  = NULL;
static IDirect3DTexture9*           g_avg   = NULL;     // 1x1 now
static IDirect3DSurface9*           g_avgS  = NULL;
static IDirect3DTexture9*           g_ad[2] = { NULL, NULL };   // 1x1 adapted, ping-pong
static IDirect3DSurface9*           g_adS[2] = { NULL, NULL };
static int                          g_adCur = 0;
static bool                         g_adValid = false;
static D3DFORMAT                    g_lumFmt = D3DFMT_UNKNOWN;  // UNKNOWN = not probed, FORCE_DWORD = none
static DWORD                        g_lastFrameMs = 0;
static IDirect3DPixelShader9*       g_psGrade = NULL;
static IDirect3DPixelShader9*       g_psPre   = NULL;
static IDirect3DPixelShader9*       g_psDown  = NULL;
static IDirect3DPixelShader9*       g_psUp    = NULL;
static IDirect3DPixelShader9*       g_psLum   = NULL;
static IDirect3DPixelShader9*       g_psAvg   = NULL;
static IDirect3DPixelShader9*       g_psAdapt = NULL;
static Reset_t                      g_realReset = NULL;
static IDirect3DPixelShader9*       g_psEasu  = NULL;   // render scale: upscale
static IDirect3DPixelShader9*       g_psRcas  = NULL;   // and sharpen
static IDirect3DTexture9*           g_upTex   = NULL;   // the upscaled frame, full size
static IDirect3DSurface9*           g_upSurf  = NULL;
static UINT                         g_upW = 0, g_upH = 0;
static bool                         g_saidScaled = false;

// ------------------------------------------------------------------ helpers
static void Log(const char* fmt, ...)
{
    char path[MAX_PATH];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "%sAnimSpeedFix.log", g_dir);
    char msg[640];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf_s(msg, sizeof(msg) - 2, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strlen(msg);
    char line[760];
    int len = _snprintf_s(line, sizeof(line), _TRUNCATE, "[postfx pid%lu] %s\r\n", GetCurrentProcessId(), msg);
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
    if (!VirtualQuery(p, &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return (SIZE_T)((const BYTE*)p - (const BYTE*)mbi.BaseAddress) + n <= mbi.RegionSize;
}

static bool Sig(DWORD at, const BYTE* sig, size_t n, const char* what)
{
    if (Readable((const void*)at, n) && memcmp((const void*)at, sig, n) == 0)
        return true;
    Log("disabled: signature mismatch for %s at 0x%08X", what, at);
    return false;
}

static bool CallTargets(DWORD site, DWORD expect)
{
    return Readable((void*)site, 5) && *(BYTE*)site == 0xE8 &&
           site + 5 + *(LONG*)(site + 1) == expect;
}

static bool WriteCall(DWORD site, void* to)
{
    DWORD old = 0;
    if (!VirtualProtect((void*)site, 5, PAGE_EXECUTE_READWRITE, &old))
        return false;
    *(BYTE*)site = 0xE8;
    *(LONG*)(site + 1) = (LONG)((DWORD)to - (site + 5));
    VirtualProtect((void*)site, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, 5);
    return true;
}

static float IniFloat(const char* key, float def, float lo, float hi)
{
    char buf[64];
    char defs[32];
    _snprintf_s(defs, sizeof(defs), _TRUNCATE, "%g", def);
    GetPrivateProfileStringA("PostFX", key, defs, buf, sizeof(buf), g_ini);
    float v = (float)atof(buf);
    if (!(v >= lo)) v = lo;
    if (v > hi) v = hi;
    return v;
}

static bool IniTime(FILETIME& t)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(g_ini, GetFileExInfoStandard, &a)) return false;
    t = a.ftLastWriteTime;
    return true;
}

static void ReadSettings()
{
    g_aa            = GetPrivateProfileIntA("PostFX", "AntiAlias", 1, g_ini) != 0;
    g_sharpen       = GetPrivateProfileIntA("PostFX", "Sharpen", 1, g_ini) != 0;
    g_sharpenAmount = IniFloat("SharpenAmount", 1.5f, 0.0f, 2.0f);
    g_edgeMin       = IniFloat("EdgeThreshold", 0.05f, 0.01f, 0.5f);
    g_subpix        = IniFloat("SubPixel", 0.75f, 0.0f, 1.0f);
    g_tone          = GetPrivateProfileIntA("PostFX", "ToneMap", 1, g_ini) != 0;
    g_grade         = GetPrivateProfileIntA("PostFX", "ColorGrade", 1, g_ini) != 0;
    g_bloom         = GetPrivateProfileIntA("PostFX", "Bloom", 1, g_ini) != 0;
    g_exposure      = GetPrivateProfileIntA("PostFX", "AutoExposure", 1, g_ini) != 0;
    g_bloomAmount   = IniFloat("BloomAmount", 1.5f, 0.0f, 1.5f);
    g_bloomThresh   = IniFloat("BloomThreshold", 0.55f, 0.0f, 1.0f);
    g_bloomKnee     = IniFloat("BloomKnee", 0.25f, 0.01f, 1.0f);
    g_gradeAmount   = IniFloat("GradeAmount", 0.35f, 0.0f, 1.0f);
    g_contrast      = IniFloat("Contrast", 1.12f, 1.0f, 2.0f);
    g_shoulder      = IniFloat("Shoulder", 0.8f, 0.3f, 0.99f);
    g_expStrength   = IniFloat("ExposureStrength", 0.5f, 0.0f, 1.0f);
    g_expMin        = IniFloat("ExposureMin", 0.55f, 0.1f, 1.0f);
    g_expMax        = IniFloat("ExposureMax", 1.8f, 1.0f, 4.0f);
    g_expDarkSec    = IniFloat("ExposureDarkSeconds", 1.2f, 0.05f, 10.0f);
    g_expBrightSec  = IniFloat("ExposureBrightSeconds", 0.5f, 0.05f, 10.0f);
    g_outline       = GetPrivateProfileIntA("PostFX", "Outline", 1, g_ini) != 0;
    g_brightness    = IniFloat("Brightness", 51.0f, 0.0f, 100.0f);
    g_userContrast  = IniFloat("UserContrast", 50.0f, 0.0f, 100.0f);
    g_renderScale   = IniFloat("RenderScale", 100.0f, 50.0f, 100.0f);
}

static bool AdjustOn()  { return g_brightness != 50.0f || g_userContrast != 50.0f; }
static bool GradeOn()   { return g_tone || g_grade || (g_bloom && g_bloomAmount > 0) || g_exposure || AdjustOn(); }
static bool AnyOn()     { return g_aa || g_sharpen || GradeOn() || g_outline; }

void PostFx_LoadSettings(const char* dir)
{
    strcpy_s(g_dir, sizeof(g_dir), dir ? dir : "");
    _snprintf_s(g_ini, sizeof(g_ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);
    g_hooks   = GetPrivateProfileIntA("PostFX", "Hooks", 1, g_ini);
    g_enabled = GetPrivateProfileIntA("Lighting", "Enabled", 1, g_ini);
    g_active  = g_enabled != 0;
    ReadSettings();
    IniTime(g_iniTime);
}

// ------------------------------------------------------------ device objects
// outline.inl's hold on the device objects
static void OutlineReleaseFrame();
static void OutlineReleaseAll();
static void OutlineForget();

static void SafeRelease(IUnknown*& p)
{
    if (p) { p->Release(); p = NULL; }
}
#define RELEASE(p) SafeRelease((IUnknown*&)(p))

// Pool-DEFAULT objects and the state block: gone before every Reset.
static void ReleaseFrameObjects()
{
    RELEASE(g_surf);
    RELEASE(g_tex);
    RELEASE(g_surf2);
    RELEASE(g_tex2);
    for (int i = 0; i < kBloomLevels; ++i) { RELEASE(g_blS[i]); RELEASE(g_bl[i]); g_blW[i] = g_blH[i] = 0; }
    g_blN = 0;
    RELEASE(g_lumS); RELEASE(g_lum);
    RELEASE(g_avgS); RELEASE(g_avg);
    for (int i = 0; i < 2; ++i) { RELEASE(g_adS[i]); RELEASE(g_ad[i]); }
    g_adValid = false;
    RELEASE(g_state);
    RELEASE(g_upSurf); RELEASE(g_upTex);
    g_upW = g_upH = 0;
    OutlineReleaseFrame();
    g_w = g_h = 0;
    g_fmt = D3DFMT_UNKNOWN;
}

static void ReleaseAll()
{
    ReleaseFrameObjects();
    RELEASE(g_decl);
    RELEASE(g_vs);
    RELEASE(g_ps);
    OutlineReleaseAll();
    RELEASE(g_psGrade); RELEASE(g_psPre); RELEASE(g_psDown); RELEASE(g_psUp);
    RELEASE(g_psLum); RELEASE(g_psAvg); RELEASE(g_psAdapt);
    RELEASE(g_psEasu); RELEASE(g_psRcas);
}

static HRESULT __stdcall ResetHook(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
{
    if (dev == g_dev)
        ReleaseFrameObjects();
    return g_realReset(dev, pp);
}

// Chain onto Reset: whatever is in the slot now (lighting.cpp's hook, or the
// runtime's own) is called after our release.
static bool HookReset(IDirect3DDevice9* dev)
{
    void** slot = &(*(void***)dev)[kVtReset];
    if (*slot == (void*)&ResetHook)
        return true;
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old))
        return false;
    g_realReset = (Reset_t)*slot;
    *slot = (void*)&ResetHook;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

// Can this device render to (and, with filter, sample filtered / blend into) fmt?
static bool FormatOk(IDirect3DDevice9* dev, D3DFORMAT fmt, bool filterAndBlend)
{
    IDirect3D9* d3d = NULL;
    D3DDEVICE_CREATION_PARAMETERS cp;
    D3DDISPLAYMODE mode;
    if (FAILED(dev->GetCreationParameters(&cp)) || FAILED(dev->GetDisplayMode(0, &mode)) ||
        FAILED(dev->GetDirect3D(&d3d)) || !d3d)
        return false;
    DWORD usage = D3DUSAGE_RENDERTARGET;
    if (filterAndBlend) usage |= D3DUSAGE_QUERY_FILTER | D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING;
    bool ok = SUCCEEDED(d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, mode.Format, usage,
                                               D3DRTYPE_TEXTURE, fmt));
    d3d->Release();
    return ok;
}

static bool MakeTarget(IDirect3DDevice9* dev, UINT w, UINT h, D3DFORMAT fmt, IDirect3DTexture9** tex,
                       IDirect3DSurface9** surf)
{
    if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, fmt, D3DPOOL_DEFAULT, tex, NULL)))
        return false;
    if (FAILED((*tex)->GetSurfaceLevel(0, surf))) {
        RELEASE(*tex);
        return false;
    }
    return true;
}

// The device, the shaders and the declaration (no frame-sized targets).
static bool EnsureShaders(IDirect3DDevice9* dev)
{
    if (dev != g_dev) {
        // A new device: its predecessor's objects went with it.
        g_surf = NULL; g_tex = NULL; g_state = NULL; g_decl = NULL; g_vs = NULL; g_ps = NULL;
        g_surf2 = NULL; g_tex2 = NULL;
        memset(g_bl, 0, sizeof(g_bl)); memset(g_blS, 0, sizeof(g_blS)); g_blN = 0;
        g_lum = NULL; g_lumS = NULL; g_avg = NULL; g_avgS = NULL;
        g_ad[0] = g_ad[1] = NULL; g_adS[0] = g_adS[1] = NULL; g_adValid = false;
        g_psGrade = g_psPre = g_psDown = g_psUp = g_psLum = g_psAvg = g_psAdapt = NULL;
        g_psEasu = g_psRcas = NULL; g_upTex = NULL; g_upSurf = NULL; g_upW = g_upH = 0;
        g_blFmt = D3DFMT_UNKNOWN; g_lumFmt = D3DFMT_UNKNOWN;
        OutlineForget();
        g_w = g_h = 0;
        g_fmt = D3DFMT_UNKNOWN;
        D3DDEVICE_CREATION_PARAMETERS cp;
        if (SUCCEEDED(dev->GetCreationParameters(&cp)) && (cp.BehaviorFlags & D3DCREATE_PUREDEVICE)) {
            if (!g_saidPure)
                Log("the device is PUREDEVICE (no state reads): post-processing off. "
                    "[Lighting] Hooks = 1 creates it without that flag");
            g_saidPure = true;
            return false;
        }
        if (!HookReset(dev)) {
            Log("could not hook Reset: post-processing off");
            g_failed = true;
            return false;
        }
        g_dev = dev;
    }
    if (!g_decl) {
        static const D3DVERTEXELEMENT9 el[] = {
            { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
            D3DDECL_END()
        };
        if (FAILED(dev->CreateVertexDeclaration(el, &g_decl)) ||
            FAILED(dev->CreateVertexShader((const DWORD*)kPostFxVS, &g_vs)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kPostFxPS, &g_ps)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kPostFxGradePS, &g_psGrade)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kPostFxPrefilterPS, &g_psPre)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kPostFxDownPS, &g_psDown)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kPostFxUpPS, &g_psUp)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kPostFxLumPS, &g_psLum)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kPostFxAvgPS, &g_psAvg)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kPostFxAdaptPS, &g_psAdapt)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kPostFxEasuPS, &g_psEasu)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kPostFxRcasPS, &g_psRcas))) {
            Log("creating the shaders failed (needs shader model 3): post-processing off");
            ReleaseAll();
            g_failed = true;
            return false;
        }
    }
    return true;
}

static bool EnsureState(IDirect3DDevice9* dev)
{
    if (!g_state && FAILED(dev->CreateStateBlock(D3DSBT_ALL, &g_state))) {
        Log("CreateStateBlock failed: post-processing off");
        g_failed = true;
        return false;
    }
    return true;
}

// The frame copy, sized like the target the passes run on.
static bool EnsureObjects(IDirect3DDevice9* dev, const D3DSURFACE_DESC& d)
{
    if (!EnsureShaders(dev))
        return false;
    D3DFORMAT fmt = (d.Format == D3DFMT_X8R8G8B8 || d.Format == D3DFMT_A8R8G8B8) ? d.Format : D3DFMT_A8R8G8B8;
    if (!g_tex || g_w != d.Width || g_h != d.Height || g_fmt != fmt) {
        ReleaseFrameObjects();
        if (!MakeTarget(dev, d.Width, d.Height, fmt, &g_tex, &g_surf)) {
            Log("creating the %ux%u frame copy failed: post-processing off", d.Width, d.Height);
            ReleaseAll();
            g_failed = true;
            return false;
        }
        g_w = d.Width; g_h = d.Height; g_fmt = fmt;
    }
    return EnsureState(dev);
}

// The grading half's own targets, made when first needed; a part whose targets
// cannot be made is skipped (logged once), the rest still runs.
static bool EnsureGraded(IDirect3DDevice9* dev)
{
    if (g_tex2) return true;
    if (MakeTarget(dev, g_w, g_h, g_fmt, &g_tex2, &g_surf2)) return true;
    Log("creating the %ux%u graded copy failed: grading runs only with anti-aliasing and sharpening off", g_w, g_h);
    return false;
}

static bool EnsureBloom(IDirect3DDevice9* dev)
{
    if (g_blN > 0) return true;
    if (g_blN < 0) return false;
    if (g_blFmt == D3DFMT_UNKNOWN)
        g_blFmt = FormatOk(dev, D3DFMT_A16B16G16R16F, true) ? D3DFMT_A16B16G16R16F : D3DFMT_A8R8G8B8;
    UINT w = g_w, h = g_h;
    int n = 0;
    for (; n < kBloomLevels; ++n) {
        w = (w + 1) / 2; h = (h + 1) / 2;
        if (w < 2 || h < 2) break;
        if (!MakeTarget(dev, w, h, g_blFmt, &g_bl[n], &g_blS[n])) {
            Log("creating bloom level %d (%ux%u) failed: bloom off", n, w, h);
            for (int i = 0; i < n; ++i) { RELEASE(g_blS[i]); RELEASE(g_bl[i]); }
            g_blN = -1;
            return false;
        }
        g_blW[n] = w; g_blH[n] = h;
    }
    g_blN = n;
    Log("bloom: %d levels from %ux%u, %s", n, g_blW[0], g_blH[0],
        g_blFmt == D3DFMT_A16B16G16R16F ? "half float" : "8-bit");
    return n > 0;
}

static bool EnsureExposure(IDirect3DDevice9* dev)
{
    if (g_lum && g_avg && g_ad[0] && g_ad[1]) return true;
    if (g_lumFmt == D3DFMT_UNKNOWN) {
        g_lumFmt = FormatOk(dev, D3DFMT_R32F, false) ? D3DFMT_R32F :
                   FormatOk(dev, D3DFMT_R16F, false) ? D3DFMT_R16F : D3DFMT_FORCE_DWORD;
        if (g_lumFmt == D3DFMT_FORCE_DWORD)
            Log("no R32F/R16F render targets: auto exposure off");
    }
    if (g_lumFmt == D3DFMT_FORCE_DWORD) return false;
    if (MakeTarget(dev, 32, 32, g_lumFmt, &g_lum, &g_lumS) && MakeTarget(dev, 1, 1, g_lumFmt, &g_avg, &g_avgS) &&
        MakeTarget(dev, 1, 1, g_lumFmt, &g_ad[0], &g_adS[0]) && MakeTarget(dev, 1, 1, g_lumFmt, &g_ad[1], &g_adS[1])) {
        g_adValid = false;
        return true;
    }
    Log("creating the exposure targets failed: auto exposure off");
    RELEASE(g_lumS); RELEASE(g_lum); RELEASE(g_avgS); RELEASE(g_avg);
    for (int i = 0; i < 2; ++i) { RELEASE(g_adS[i]); RELEASE(g_ad[i]); }
    g_lumFmt = D3DFMT_FORCE_DWORD;
    return false;
}

// ------------------------------------------------------------------ the pass
static void Sampler(IDirect3DDevice9* dev, DWORD s, IDirect3DBaseTexture9* tex, bool linear)
{
    dev->SetTexture(s, tex);
    D3DTEXTUREFILTERTYPE f = linear ? D3DTEXF_LINEAR : D3DTEXF_POINT;
    dev->SetSamplerState(s, D3DSAMP_MINFILTER, f);
    dev->SetSamplerState(s, D3DSAMP_MAGFILTER, f);
    dev->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, FALSE);
}

// One triangle over a w x h target; D3D9 maps pixel centres to integer
// positions, so the positions move half a pixel up-left (xy = clip, zw = uv).
static HRESULT DrawFull(IDirect3DDevice9* dev, IDirect3DSurface9* target, UINT w, UINT h)
{
    dev->SetRenderTarget(0, target);
    D3DVIEWPORT9 vp = { 0, 0, w, h, 0.0f, 1.0f };
    dev->SetViewport(&vp);
    float ox = -1.0f / w, oy = 1.0f / h;
    const float tri[3][4] = {
        { -1 + ox,  1 + oy, 0, 0 },
        {  3 + ox,  1 + oy, 2, 0 },
        { -1 + ox, -3 + oy, 0, 2 },
    };
    return dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(tri[0]));
}

// The zone's light colour as a tint of luminance 1, held within 0.5 of white
// (a dark or missing colour gives white: no tint).
static void Tint(DWORD at, float out[4])
{
    out[0] = out[1] = out[2] = 1.0f; out[3] = 0.0f;
    if (!Readable((const void*)at, 4)) return;
    DWORD c = *(const DWORD*)at;
    float r = ((c >> 16) & 255) / 255.0f, g = ((c >> 8) & 255) / 255.0f, b = (c & 255) / 255.0f;
    r = powf(r, 2.2f); g = powf(g, 2.2f); b = powf(b, 2.2f);
    float l = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    if (l < 0.01f) return;
    float t[3] = { r / l - 1, g / l - 1, b / l - 1 };
    float len = sqrtf(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
    float k = len > 0.5f ? 0.5f / len : 1.0f;
    for (int i = 0; i < 3; ++i) out[i] = 1 + t[i] * k;
}

// Returns false when it did not draw (off, unsupported, a failure).
static bool RunPass(IDirect3DDevice9* dev, bool aa, bool sharpen)
{
    IDirect3DSurface9* rt = NULL;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt)
        return false;
    D3DSURFACE_DESC d = {};
    rt->GetDesc(&d);
    if (d.MultiSampleType != D3DMULTISAMPLE_NONE)
        aa = false;                    // the hardware anti-aliased it already
    bool grade = GradeOn();
    if ((!aa && !sharpen && !grade) || d.Width < 8 || d.Height < 8 || !EnsureObjects(dev, d) ||
        FAILED(dev->StretchRect(rt, NULL, g_surf, NULL, D3DTEXF_NONE))) {
        rt->Release();
        return false;
    }
    bool bloom = grade && g_bloom && g_bloomAmount > 0 && EnsureBloom(dev);
    bool expo  = grade && g_exposure && EnsureExposure(dev);
    bool aaPass = aa || sharpen;
    if (grade && aaPass && !EnsureGraded(dev))
        aaPass = false;                // grading wins: the frame still gets its look
    // Both on: anti-alias first, then sharpen the anti-aliased picture in a
    // second draw. In one draw the AA claims every pixel with a little contrast
    // (most texture detail) and sharpening only ever reached the faintest
    // detail: the owner saw no difference (2026-12-20).
    bool twoPass = aaPass && aa && sharpen && g_sharpenAmount > 0 && EnsureGraded(dev);

    g_state->Capture();
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                D3DCOLORWRITEENABLE_BLUE);
    dev->SetVertexDeclaration(g_decl);
    dev->SetVertexShader(g_vs);
    HRESULT hr = D3D_OK;

    // ---- bloom: prefilter to half size, down the chain, back up adding
    if (bloom) {
        float c[8] = { 1.0f / g_w, 1.0f / g_h, 0, 0, g_bloomThresh, g_bloomKnee, 0, 0 };
        dev->SetPixelShader(g_psPre);
        dev->SetPixelShaderConstantF(0, c, 2);
        Sampler(dev, 0, g_tex, true);
        DrawFull(dev, g_blS[0], g_blW[0], g_blH[0]);
        dev->SetPixelShader(g_psDown);
        for (int i = 1; i < g_blN; ++i) {
            float t[4] = { 1.0f / g_blW[i - 1], 1.0f / g_blH[i - 1], 0, 0 };
            dev->SetPixelShaderConstantF(0, t, 1);
            Sampler(dev, 0, g_bl[i - 1], true);
            DrawFull(dev, g_blS[i], g_blW[i], g_blH[i]);
        }
        dev->SetPixelShader(g_psUp);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
        for (int i = g_blN - 1; i > 0; --i) {
            float t[4] = { 0.5f / g_blW[i], 0.5f / g_blH[i], 0, 0 };
            dev->SetPixelShaderConstantF(0, t, 1);
            Sampler(dev, 0, g_bl[i], true);
            DrawFull(dev, g_blS[i - 1], g_blW[i - 1], g_blH[i - 1]);
        }
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    }

    // ---- exposure: log luminance 32x32 -> 1x1 now -> adapted (ping-pong)
    if (expo) {
        DWORD now = GetTickCount();
        float dt = g_adValid ? (now - g_lastFrameMs) / 1000.0f : 0.0f;
        if (dt < 0 || dt > 0.25f) dt = 0.25f;
        g_lastFrameMs = now;
        dev->SetPixelShader(g_psLum);
        Sampler(dev, 0, g_tex, true);
        DrawFull(dev, g_lumS, 32, 32);
        dev->SetPixelShader(g_psAvg);
        Sampler(dev, 0, g_lum, false);
        DrawFull(dev, g_avgS, 1, 1);
        int next = g_adCur ^ 1;
        float c[4] = { dt, g_expDarkSec, g_expBrightSec, g_adValid ? 1.0f : 0.0f };
        dev->SetPixelShader(g_psAdapt);
        dev->SetPixelShaderConstantF(0, c, 1);
        Sampler(dev, 0, NULL, false);
        Sampler(dev, 2, g_avg, false);
        Sampler(dev, 3, g_ad[g_adCur], false);
        DrawFull(dev, g_adS[next], 1, 1);
        g_adCur = next;
        g_adValid = true;
    } else {
        g_adValid = false;             // start fresh when it comes back
    }

    // ---- grade: bloom + exposure + split toning + filmic curve, one draw
    IDirect3DTexture9* aaSrc = g_tex;
    if (grade) {
        float amb[4], dir[4];
        Tint(kAmbientColorAt, amb);
        Tint(kDirectColorAt, dir);
        float c[20] = {
            g_tone ? 1.0f : 0.0f, g_grade ? g_gradeAmount : 0.0f,
            bloom ? g_bloomAmount * 0.8f / g_blN : 0.0f, expo ? 1.0f : 0.0f,
            amb[0], amb[1], amb[2], 0,
            dir[0], dir[1], dir[2], 0,
            g_contrast, g_shoulder, g_expStrength, log2f(g_expMin),
            log2f(ExposureCeiling()), (g_brightness - 50.0f) * 0.005f, 1.0f + (g_userContrast - 50.0f) * 0.01f, 0,
        };
        dev->SetPixelShader(g_psGrade);
        dev->SetPixelShaderConstantF(0, c, 5);
        Sampler(dev, 0, g_tex, false);
        Sampler(dev, 1, bloom ? g_bl[0] : NULL, true);
        Sampler(dev, 2, expo ? g_avg : NULL, false);
        Sampler(dev, 3, expo ? g_ad[g_adCur] : NULL, false);
        if (aaPass) {
            hr = DrawFull(dev, g_surf2, g_w, g_h);
            aaSrc = g_tex2;
        } else {
            hr = DrawFull(dev, rt, d.Width, d.Height);
        }
        for (DWORD s = 1; s < 4; ++s) dev->SetTexture(s, NULL);
    }

    // ---- edge anti-aliasing + sharpening, into the back buffer
    if (aaPass && SUCCEEDED(hr) && twoPass) {
        // the copy the AA does not read is free by now (bloom and exposure are done)
        IDirect3DTexture9* midTex  = aaSrc == g_tex2 ? g_tex : g_tex2;
        IDirect3DSurface9* midSurf = aaSrc == g_tex2 ? g_surf : g_surf2;
        dev->SetPixelShader(g_ps);
        Sampler(dev, 0, aaSrc, true);
        float c[8] = {
            1.0f / d.Width, 1.0f / d.Height, (float)d.Width, (float)d.Height,
            1.0f, 0.0f, g_edgeMin, g_subpix,
        };
        dev->SetPixelShaderConstantF(0, c, 2);
        hr = DrawFull(dev, midSurf, d.Width, d.Height);
        if (SUCCEEDED(hr)) {
            Sampler(dev, 0, midTex, true);
            c[4] = 0.0f;
            c[5] = g_sharpenAmount;
            dev->SetPixelShaderConstantF(0, c, 2);
            hr = DrawFull(dev, rt, d.Width, d.Height);
        }
    } else if (aaPass && SUCCEEDED(hr)) {
        dev->SetPixelShader(g_ps);
        Sampler(dev, 0, aaSrc, true);
        float c[8] = {
            1.0f / d.Width, 1.0f / d.Height, (float)d.Width, (float)d.Height,
            aa ? 1.0f : 0.0f, sharpen ? g_sharpenAmount : 0.0f, g_edgeMin, g_subpix,
        };
        dev->SetPixelShaderConstantF(0, c, 2);
        hr = DrawFull(dev, rt, d.Width, d.Height);
    }

    for (DWORD s = 0; s < 4; ++s) dev->SetTexture(s, NULL);
    dev->SetRenderTarget(0, rt);
    rt->Release();
    g_state->Apply();
    // The state block put the device back without the device hooks seeing it:
    // set the shaders again through them so their trackers match the device.
    IDirect3DVertexShader9* vs = NULL;
    if (SUCCEEDED(dev->GetVertexShader(&vs))) {
        dev->SetVertexShader(vs);
        if (vs) vs->Release();
    }
    IDirect3DPixelShader9* ps = NULL;
    if (SUCCEEDED(dev->GetPixelShader(&ps))) {
        dev->SetPixelShader(ps);
        if (ps) ps->Release();
    }
    return SUCCEEDED(hr);
}

// ------------------------------------------------------------------ upscale
// The full-screen draw states shared with the pass above (the state block holds
// the game's).
static void UpscaleStates(IDirect3DDevice9* dev)
{
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                D3DCOLORWRITEENABLE_BLUE);
    dev->SetVertexDeclaration(g_decl);
    dev->SetVertexShader(g_vs);
}

// RCAS's strength from the sharpening slider: its default 0.6 is FSR's own
// recommended 0.2 stops (0.87), the top of the slider is the full filter.
static float RcasStrength()
{
    float a = g_sharpenAmount;
    float s = a <= 0.6f ? a / 0.6f * 0.87f : 0.87f + (a - 0.6f) / 0.9f * 0.13f;
    return s < 0 ? 0 : s > 1 ? 1 : s;
}

// Put the real targets back and bring the scaled world up to the back buffer:
// EASU, then RCAS when sharpening is on. Anything missing: a bilinear stretch.
static bool Upscale(IDirect3DDevice9* dev)
{
    IDirect3DTexture9* scene = RenderScale_Scene();
    RenderScale_End(false);
    IDirect3DSurface9* rt = NULL;
    if (!scene || FAILED(dev->GetRenderTarget(0, &rt)) || !rt)
        return false;
    D3DSURFACE_DESC d = {}, sd = {};
    rt->GetDesc(&d);
    scene->GetLevelDesc(0, &sd);
    bool rcas = g_sharpen && g_sharpenAmount > 0;
    bool ready = EnsureShaders(dev) && EnsureState(dev);
    if (ready && rcas && (!g_upTex || g_upW != d.Width || g_upH != d.Height)) {
        RELEASE(g_upSurf); RELEASE(g_upTex);
        D3DFORMAT fmt = d.Format == D3DFMT_X8R8G8B8 ? d.Format : D3DFMT_A8R8G8B8;
        if (MakeTarget(dev, d.Width, d.Height, fmt, &g_upTex, &g_upSurf)) {
            g_upW = d.Width; g_upH = d.Height;
        } else {
            rcas = false;
        }
    }
    bool drew = false;
    if (ready) {
        g_state->Capture();
        UpscaleStates(dev);
        float easu[4] = { (float)sd.Width, (float)sd.Height, 1.0f / sd.Width, 1.0f / sd.Height };
        dev->SetPixelShader(g_psEasu);
        dev->SetPixelShaderConstantF(0, easu, 1);
        Sampler(dev, 0, scene, false);
        HRESULT hr = DrawFull(dev, rcas ? g_upSurf : rt, d.Width, d.Height);
        if (rcas && SUCCEEDED(hr)) {
            float c[4] = { 1.0f / d.Width, 1.0f / d.Height, RcasStrength(), 0 };
            dev->SetPixelShader(g_psRcas);
            dev->SetPixelShaderConstantF(0, c, 1);
            Sampler(dev, 0, g_upTex, false);
            hr = DrawFull(dev, rt, d.Width, d.Height);
        }
        drew = SUCCEEDED(hr);
        dev->SetTexture(0, NULL);
        dev->SetRenderTarget(0, rt);
        g_state->Apply();
        // as after the main pass: tell the device hooks what the shaders are now
        IDirect3DVertexShader9* vs = NULL;
        if (SUCCEEDED(dev->GetVertexShader(&vs))) { dev->SetVertexShader(vs); if (vs) vs->Release(); }
        IDirect3DPixelShader9* ps = NULL;
        if (SUCCEEDED(dev->GetPixelShader(&ps))) { dev->SetPixelShader(ps); if (ps) ps->Release(); }
    }
    if (!drew) {
        IDirect3DSurface9* src = NULL;
        if (SUCCEEDED(scene->GetSurfaceLevel(0, &src))) {
            dev->StretchRect(src, NULL, rt, NULL, D3DTEXF_LINEAR);
            src->Release();
        }
    }
    rt->Release();
    if (drew && !g_saidScaled) {
        g_saidScaled = true;
        Log("render scale: %ux%u -> %ux%u, RCAS %s", sd.Width, sd.Height, d.Width, d.Height, rcas ? "on" : "off");
    }
    return drew;
}

#include "outline.inl"

static void OutlineReleaseFrame()
{
    RELEASE(g_maskSurf); RELEASE(g_mask);
    g_maskUsed = false;
}
static void OutlineReleaseAll() { RELEASE(g_psOutline); }
static void OutlineForget() { g_maskSurf = NULL; g_mask = NULL; g_psOutline = NULL; g_maskUsed = false; }

// ------------------------------------------------------------------ the switch
static void Poll()
{
    GfxOptions_Poll();                 // the Centurion Graphics page -> the ini (also from lighting.cpp)
    DWORD now = GetTickCount();
    if ((int)(now - g_nextPoll) >= 0) {
        g_nextPoll = now + 250;
        if (g_cvarOk) {
            BYTE* cv = (BYTE*)((CVarLookup_t)kCVarLookup)(kCVarName);
            const char* v = cv ? *(const char**)(cv + kCVarValue) : NULL;
            if (v && *v) {
                bool on = atoi(v) != 0;
                if (on != g_active) {
                    g_active = on;
                    Log("%s = %s: post-processing %s", kCVarName, v, on ? "on" : "off");
                    if (!on)
                        ReleaseFrameObjects();     // give the frame copy's memory back
                }
            }
        }
    }
    if ((int)(now - g_nextIni) >= 0) {
        g_nextIni = now + 1000;
        FILETIME t;
        if (IniTime(t) && CompareFileTime(&t, &g_iniTime) != 0) {
            g_iniTime = t;
            ReadSettings();
            Log("ini changed: AntiAlias %d, Sharpen %d (%.2f), ToneMap %d, ColorGrade %d (%.2f), Bloom %d (%.2f), "
                "AutoExposure %d, RenderScale %.0f", g_aa, g_sharpen, g_sharpenAmount, g_tone, g_grade, g_gradeAmount,
                g_bloom, g_bloomAmount, g_exposure, g_renderScale);
        }
    }
    // the next frame's world (renderscale.cpp): only with Centurion graphics on
    RenderScale_SetScale(g_scaleReady && g_active && !g_failed ? g_renderScale / 100.0f : 1.0f);
}

static void __cdecl WorldEndHook()
{
    ((void(__cdecl*)())kWorldEffects)();   // (under render scale: still in the scaled targets)
    if (g_failed) {
        RenderScale_SetScale(1.0f);
        RenderScale_End(true);
        return;
    }
    __try {
        Poll();
        bool scaled = RenderScale_Active();
        // The outline follows its own box only, not the master switch (owner,
        // 2026-12-20): with Centurion graphics off it is the only thing drawn.
        if (!scaled && (!g_active || !AnyOn()) && !g_outline) {
            OutlineEndFrame();
            return;
        }
        BYTE* gx = *(BYTE**)kGxDevicePtr;
        IDirect3DDevice9* dev = gx ? *(IDirect3DDevice9**)(gx + kGx_D3DDevice) : NULL;
        if (!dev || dev->TestCooperativeLevel() != D3D_OK)
            return;                        // renderscale.cpp closes a redirect left open
        FrameCheck_Enter(dev, kFcPostFx, !scaled);   // under render scale it ends the redirect on purpose
        // RCAS does the sharpening of a scaled frame, after the upscale
        bool drew = g_active && RunPass(dev, g_aa != 0, g_sharpen != 0 && !scaled);
        if (scaled)
            drew = Upscale(dev) || drew;
        // after the anti-aliasing: the line stays crisp. The device is taken
        // here too, so the outline works with every other part switched off.
        if (g_outline && EnsureShaders(dev) && EnsureState(dev))
            OutlineComposite(dev);
        FrameCheck_Leave(dev, kFcPostFx);
        OutlineEndFrame();
        if (drew && !g_saidRun) {
            g_saidRun = true;
            Log("first frame drawn: %ux%u, anti-aliasing %d, sharpening %d (%.2f), tone %d, grade %d, bloom %d "
                "(%d levels), exposure %d", g_w, g_h, g_aa, g_sharpen, g_sharpenAmount, g_tone, g_grade, g_bloom,
                g_blN, g_exposure);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
        RenderScale_SetScale(1.0f);
        Log("fault in the pass (0x%08lX): post-processing off for this session", GetExceptionCode());
    }
}

void PostFx_Install()
{
    if (g_installed)
        return;
    g_installed = true;
    if (!g_hooks) {
        Log("[PostFX] Hooks = 0: renderer left alone");
        return;
    }
    if (!Sig(kWorldEffects, kWorldEffectsSig, sizeof(kWorldEffectsSig), "world effects 0x8C1010"))
        return;
    if (!CallTargets(kSiteWorldEnd, kWorldEffects)) {
        Log("disabled: 0x%08X is not `call 0x%08X` (another mod patched it?)", kSiteWorldEnd, kWorldEffects);
        return;
    }
    g_cvarOk = Sig(kCVarLookup, kCVarLookupSig, sizeof(kCVarLookupSig), "CVar lookup");
    if (!WriteCall(kSiteWorldEnd, (void*)&WorldEndHook)) {
        Log("disabled: could not patch 0x%08X", kSiteWorldEnd);
        return;
    }
    Log("installed at 0x%08X (follows %s, now %s; AntiAlias %d, Sharpen %d, ToneMap %d, ColorGrade %d, Bloom %d, "
        "AutoExposure %d)", kSiteWorldEnd, kCVarName, g_active ? "on" : "off", g_aa, g_sharpen, g_tone, g_grade,
        g_bloom, g_exposure);
    OutlineInstall();
    g_scaleReady = RenderScale_Install(g_dir);
}
