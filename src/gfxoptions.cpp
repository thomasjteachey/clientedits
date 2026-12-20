// gfxoptions.cpp - the CVars behind Video > Effects > Centurion Graphics
// (framexml/CenturionGraphics.lua): one per switch or slider of the lighting
// (lighting.cpp) and the post-world image pass (postfx.cpp).
//
// The ini stays the authority. Each CVar is registered with its ini key's
// current value; when the page changes a CVar, the new value is written to that
// key, and the module that owns it re-reads its section (both watch the ini's
// write time, at most a second later). So hand edits of AnimSpeedFix.ini and the
// page never disagree, and a client without the page keeps working from the ini.
//
// The master switch, centurionGraphics, stays lighting.cpp's (it predates this
// page and is mirrored to [Lighting] Enabled the same way).

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gfxoptions.h"
#include "exefixes.h"

static const DWORD kCVarRegister      = 0x00767FC0;   // cdecl, 9 args (nametag.cpp)
static const BYTE  kCVarRegisterSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x53 };
static const DWORD kCVarLookup        = 0x00767460;   // cdecl(name) -> CVar* or 0
static const BYTE  kCVarLookupSig[]   = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x85, 0xC0 };
static const int   kCVarValue         = 0x28;         // char* current value

typedef void* (__cdecl* CVarRegister_t)(const char* name, int unknown, int flags, const char* def,
                                        void* callback, int category, int unk0, int userArg, int unk1);
typedef void* (__cdecl* CVarLookup_t)(const char* name);

struct Option {
    const char* cvar;
    const char* section;
    const char* key;
    const char* def;
    float lo, hi;          // lo == hi: a switch (0/1)
    char  last[16];        // the value last written to (or read from) the ini
};

static Option g_opts[] = {
    { "centurionAO",             "Lighting", "AmbientOcclusion", "1",   0, 0 },
    { "centurionSunShadows",     "Lighting", "SunShadows",       "1",   0, 0 },
    { "centurionContactShadows", "Lighting", "ContactShadows",   "1",   0, 0 },
    { "centurionShadowQuality",  "Lighting", "ShadowQuality",    "3",   1.0f, 3.0f },
    { "centurionGI",             "Lighting", "GI",               "1",   0, 0 },
    { "centurionPointLights",    "Lighting", "PointLights",      "1",   0, 0 },
    { "centurionPointLightStrength", "Lighting", "PointLightStrength", "0.9", 0.0f, 2.0f },
    { "centurionAntiAlias",      "PostFX",   "AntiAlias",        "1",   0, 0 },
    { "centurionSharpen",        "PostFX",   "Sharpen",          "1",   0, 0 },
    { "centurionSharpenAmount",  "PostFX",   "SharpenAmount",    "1.5", 0.0f, 1.5f },
    { "centurionToneMap",        "PostFX",   "ToneMap",          "1",   0, 0 },
    { "centurionColorGrade",     "PostFX",   "ColorGrade",       "1",   0, 0 },
    { "centurionBloom",          "PostFX",   "Bloom",            "1",   0, 0 },
    { "centurionBloomAmount",    "PostFX",   "BloomAmount",      "1.5", 0.0f, 1.5f },
    { "centurionAutoExposure",   "PostFX",   "AutoExposure",     "1",   0, 0 },
    { "centurionOutline",        "PostFX",   "Outline",          "1",   0, 0 },
    { "centurionBrightness",     "PostFX",   "Brightness",       "51",  0.0f, 100.0f },
    { "centurionContrast",       "PostFX",   "UserContrast",     "50",  0.0f, 100.0f },
    { "centurionRenderScale",    "PostFX",   "RenderScale",      "100", 50.0f, 100.0f },
    { "centurionHeightFog",      "Atmosphere", "HeightFog",      "1",   0, 0 },
    { "centurionSoftParticles",  "Atmosphere", "SoftParticles",  "1",   0, 0 },
    { "centurionVolumetrics",    "Atmosphere", "Volumetrics",    "1",   0, 0 },
    { "centurionVolumetricStrength", "Atmosphere", "VolumetricStrength", "1.0", 0.0f, 2.0f },
    { "centurionGroundMist",     "Atmosphere", "GroundMist",     "1",   0, 0 },
    { "centurionGroundMistStrength", "Atmosphere", "GroundMistStrength", "1.0", 0.0f, 2.0f },
    { "centurionWeather",        "Weather",    "Precipitation",  "1",   0, 0 },
    { "centurionWeatherDensity", "Weather",    "Density",        "2.0", 0.0f, 2.0f },
    { "centurionWetSurfaces",    "Weather",    "WetSurfaces",    "1",   0, 0 },
    // the Centurion World page (framexml/CenturionWorld.lua): water.cpp
    { "centurionWater",            "Water",  "Enabled",          "1",   0, 0 },
    { "centurionWaterReflections", "Water",  "Reflections",      "1",   0, 0 },
    // no longer read (the wave strength is the liquid's own, as in Forever); kept so
    // an older options page that still sets it does not raise an error
    { "centurionWaterWaves",       "Water",  "Waves",            "1.0", 0.0f, 2.0f },
    { "centurionWakes",            "Water",  "Wakes",            "1",   0, 0 },
    { "centurionUnderwater",       "Water",  "Underwater",       "1",   0, 0 },
    // materials.cpp: surface detail (bumps) and the specular sheen
    { "centurionMaterials",        "Materials", "Enabled",       "1",   0, 0 },
    { "centurionMaterialBumps",    "Materials", "Bumps",         "0.15", 0.0f, 2.0f },
    { "centurionMaterialShine",    "Materials", "Shine",         "2.0", 0.0f, 2.0f },
    // Texture normal maps have no CVar: always on with Surface detail (owner,
    // 2026-12-20), so an old [Materials] NormalMaps = 0 is ignored too.
    // the Sky page (framexml/CenturionSky.lua): sky.cpp
    { "centurionSky",              "Sky",    "Enabled",          "1",   0, 0 },
    { "centurionSkyClouds",        "Sky",    "Clouds",           "1",   0, 0 },
    { "centurionSkyCloudCover",    "Sky",    "CloudCover",       "0.20", 0.0f, 1.0f },
    { "centurionSkyHaze",          "Sky",    "Haze",             "1",   0, 0 },
    { "centurionSkyHazeStrength",  "Sky",    "HazeMax",          "0.35", 0.0f, 1.0f },
    { "centurionDarkNights",       "Sky",    "DarkNights",       "1",   0, 0 },
    { "centurionNightDarkness",    "Sky",    "NightDarkness",    "0.50", 0.0f, 1.0f },
    // exefixes.cpp (St0ny's patcher fixes); they work with Centurion graphics off
    { "centurionLightsStay",       "ExeFixes", "LightsStay",     "1",   0, 0 },
    { "centurionSolidZoom",        "ExeFixes", "SolidZoom",      "1",   0, 0 },
    { "centurionIconSnap",         "ExeFixes", "IconSnap",       "1",   0, 0 },
    { "centurionHDPortraits",      "ExeFixes", "HDPortraits",    "1",   0, 0 },
    { "centurionHDFonts",          "ExeFixes", "HDFonts",        "1",   0, 0 },
    // 1 once CenturionGraphics.lua has given the game's own view CVars (farclip,
    // grass, object detail) Centurion's defaults, so it happens once per install
    { "centurionViewDefaults",     "View",   "DefaultsApplied",  "0",   0, 0 },
};
static const int kOpts = sizeof(g_opts) / sizeof(g_opts[0]);

// View distance: the page's slider is the game's own farclip CVar (the same one
// Video > Effects > View Distance sets), so there is nothing to mirror. What the
// DLL changes is how far it may go: the engine clamps farclip in 0x780770 to
// 183.33 .. 1583.33 yd (791.67 on cards it thinks have under 1 GB unless
// farClipOverride = 1), and GetCVarMax("farclip"), which sizes the stock slider,
// answers a hard 1277 (0x514EFE in game, 0x4DE05A at the glue screens). All
// three caps become [View] MaxDistance. Terrain streaming follows farclip
// (0x7CC0B0 sizes the loaded tile box from it), so nothing else needs patching.
// MaxDistance = 0 leaves the client stock.
static const DWORD kFarclipCapLow   = 0x00A3E70C;   // float 791.6667
static const DWORD kFarclipCapHigh  = 0x00A3E710;   // float 1583.3334
static const DWORD kFarclipLuaMax   = 0x009F57D8;   // double 1277.0
static const float kFarclipStockLow = 791.6667f, kFarclipStockHigh = 1583.3334f;
static const float kFarclipMaxLimit = 5000.0f;
static float g_maxDistance = 2500.0f;

// Ground clutter and object detail (docs/GROUND_DETAIL_RE.md). Like farclip the
// sliders on the page are the game's own CVars; the DLL only moves the limits
// the CVar callbacks enforce. Both limit constants are shared with unrelated
// code, so the two `fld dword [const]` instructions are pointed at our floats.
//   groundEffectDist  140 -> [View] MaxGroundDistance (default 300)
//   environmentDetail 1.5 -> [View] MaxDetail         (default 3)
//   groundEffectDensity already accepts 16..256, the size of the engine's
//   per-chunk placement arrays: nothing to patch. 0 leaves a limit stock.
static const DWORD kFldGroundDist  = 0x0078DB2D;   // fld dword [0x9E8CFC] (140.0)
static const DWORD kFldDetail      = 0x0078DC7D;   // fld dword [0xA41B18] (1.5)
static const BYTE  kFldGroundSig[] = { 0xD9, 0x05, 0xFC, 0x8C, 0x9E, 0x00 };
static const BYTE  kFldDetailSig[] = { 0xD9, 0x05, 0x18, 0x1B, 0xA4, 0x00 };
static float g_maxGroundDist = 300.0f;
static float g_maxDetail     = 3.0f;

static char  g_dir[MAX_PATH];
static char  g_ini[MAX_PATH];
static void Log(const char* fmt, ...);
static bool Sig(DWORD at, const BYTE* sig, size_t n);

static bool RepointFld(DWORD at, const BYTE* sig, const float* value)
{
    if (!Sig(at, sig, 6)) return false;
    DWORD old;
    if (!VirtualProtect((void*)(at + 2), 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    *(DWORD*)(at + 2) = (DWORD)value;
    VirtualProtect((void*)(at + 2), 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)at, 6);
    return true;
}

static float LimitKey(const char* key, float def, float stock, float most)
{
    char buf[32];
    _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%g", def);
    GetPrivateProfileStringA("View", key, buf, buf, sizeof(buf), g_ini);
    float v = (float)atof(buf);
    if (!(v > 0.0f)) return 0.0f;
    if (v < stock) return stock;
    return v > most ? most : v;
}

static void ApplyDetailLimits()
{
    g_maxGroundDist = LimitKey("MaxGroundDistance", 300.0f, 140.0f, 600.0f);
    g_maxDetail     = LimitKey("MaxDetail", 3.0f, 1.5f, 5.0f);
    if (g_maxGroundDist > 0.0f)
        Log(RepointFld(kFldGroundDist, kFldGroundSig, &g_maxGroundDist)
                ? "ground clutter: groundEffectDist may go to %.0f yd (stock 140)"
                : "ground clutter: 0x78DB2D is not the stock instruction; distance left stock (%.0f)",
            g_maxGroundDist);
    if (g_maxDetail > 0.0f)
        Log(RepointFld(kFldDetail, kFldDetailSig, &g_maxDetail)
                ? "object detail: environmentDetail may go to %.1f (stock 1.5)"
                : "object detail: 0x78DC7D is not the stock instruction; left stock (%.1f)",
            g_maxDetail);
}

static bool WriteConst(DWORD at, const void* value, size_t n)
{
    DWORD old;
    if (!VirtualProtect((void*)at, n, PAGE_READWRITE, &old)) return false;
    memcpy((void*)at, value, n);
    VirtualProtect((void*)at, n, old, &old);
    return true;
}

static void ApplyViewDistance()
{
    if (g_maxDistance <= 0.0f) {
        Log("view distance: [View] MaxDistance = 0, engine caps left stock");
        return;
    }
    // .rdata of Wow.exe: always mapped and readable.
    float low = *(const float*)kFarclipCapLow;
    float high = *(const float*)kFarclipCapHigh;
    double luaMax = *(const double*)kFarclipLuaMax;
    if (fabsf(low - kFarclipStockLow) > 0.01f || fabsf(high - kFarclipStockHigh) > 0.01f ||
        luaMax != 1277.0) {
        Log("view distance: caps not the stock values (%.2f, %.2f, %.1f); left alone", low, high, luaMax);
        return;
    }
    float cap = g_maxDistance;
    double capD = cap;
    if (!WriteConst(kFarclipCapLow, &cap, sizeof(cap)) ||
        !WriteConst(kFarclipCapHigh, &cap, sizeof(cap)) ||
        !WriteConst(kFarclipLuaMax, &capD, sizeof(capD))) {
        Log("view distance: VirtualProtect failed; caps left stock");
        return;
    }
    Log("view distance: farclip may go to %.0f yd (stock 1583, slider 1277)", cap);
}

static bool  g_ok        = false;   // the CVar functions are where we expect
static bool  g_registered = false;
static DWORD g_nextPoll  = 0;

static void Log(const char* fmt, ...)
{
    char path[MAX_PATH];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "%sAnimSpeedFix.log", g_dir);
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf_s(msg, sizeof(msg) - 2, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strlen(msg);
    char line[640];
    int len = _snprintf_s(line, sizeof(line), _TRUNCATE, "[gfxoptions pid%lu] %s\r\n", GetCurrentProcessId(), msg);
    if (len < 0) return;
    HANDLE h = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w;
    WriteFile(h, line, (DWORD)len, &w, NULL);
    CloseHandle(h);
}

static bool Sig(DWORD at, const BYTE* sig, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery((const void*)at, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    return memcmp((const void*)at, sig, n) == 0;
}

// A value as the ini stores it: "0"/"1" for a switch, two decimals for a slider.
static void Normalise(const Option& o, const char* in, char* out, size_t cap)
{
    float v = (float)atof(in);
    if (o.lo == o.hi) {
        _snprintf_s(out, cap, _TRUNCATE, "%d", v != 0.0f ? 1 : 0);
        return;
    }
    if (!(v >= o.lo)) v = o.lo;
    if (v > o.hi) v = o.hi;
    _snprintf_s(out, cap, _TRUNCATE, "%.2f", v);
}

void GfxOptions_LoadSettings(const char* dir)
{
    strcpy_s(g_dir, sizeof(g_dir), dir ? dir : "");
    _snprintf_s(g_ini, sizeof(g_ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);
    for (int i = 0; i < kOpts; ++i) {
        char buf[32];
        GetPrivateProfileStringA(g_opts[i].section, g_opts[i].key, g_opts[i].def, buf, sizeof(buf), g_ini);
        Normalise(g_opts[i], buf, g_opts[i].last, sizeof(g_opts[i].last));
    }
    char buf[32];
    _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%.0f", g_maxDistance);
    GetPrivateProfileStringA("View", "MaxDistance", buf, buf, sizeof(buf), g_ini);
    float maxDist = (float)atof(buf);
    if (!(maxDist > 0.0f)) maxDist = 0.0f;
    else if (maxDist < kFarclipStockHigh) maxDist = kFarclipStockHigh;
    else if (maxDist > kFarclipMaxLimit) maxDist = kFarclipMaxLimit;
    g_maxDistance = maxDist;
    ApplyViewDistance();
    ApplyDetailLimits();

    g_ok = Sig(kCVarRegister, kCVarRegisterSig, sizeof(kCVarRegisterSig)) &&
           Sig(kCVarLookup, kCVarLookupSig, sizeof(kCVarLookupSig));
    if (!g_ok)
        Log("CVar functions not found: the Centurion Graphics page will not show; the ini still works");
}

void GfxOptions_WorldLuaReady()
{
    if (!g_ok) return;
    int done = 0;
    for (int i = 0; i < kOpts; ++i) {
        __try {
            ((CVarRegister_t)kCVarRegister)(g_opts[i].cvar, 0, 0x10, g_opts[i].last,
                // HD fonts switch at once (exefixes.cpp); the rest are polled
                strcmp(g_opts[i].cvar, "centurionHDFonts") == 0 ? ExeFixes_HDFontsCallback() : NULL,
                4, 0, 1, 0);
            ++done;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            g_ok = false;
            Log("registering %s faulted: the page's CVars are off for this session", g_opts[i].cvar);
            return;
        }
    }
    if (!g_registered)
        Log("registered %d CVars for the Centurion Graphics page", done);
    g_registered = true;
}

void GfxOptions_Poll()
{
    ExeFixes_Poll();                   // rate-limited itself; also follows hand edits of the ini
    if (!g_ok || !g_registered) return;
    DWORD now = GetTickCount();
    if ((int)(now - g_nextPoll) < 0) return;
    g_nextPoll = now + 250;
    __try {
        for (int i = 0; i < kOpts; ++i) {
            Option& o = g_opts[i];
            BYTE* cv = (BYTE*)((CVarLookup_t)kCVarLookup)(o.cvar);
            const char* v = cv ? *(const char**)(cv + kCVarValue) : NULL;
            if (!v || !*v) continue;
            char norm[16];
            Normalise(o, v, norm, sizeof(norm));
            if (strcmp(norm, o.last) == 0) continue;
            strcpy_s(o.last, sizeof(o.last), norm);
            WritePrivateProfileStringA(o.section, o.key, norm, g_ini);
            Log("%s = %s -> [%s] %s", o.cvar, norm, o.section, o.key);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_ok = false;
        Log("fault reading the page's CVars: off for this session");
    }
}
