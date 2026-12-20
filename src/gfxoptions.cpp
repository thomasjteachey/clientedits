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
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gfxoptions.h"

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
    { "centurionAntiAlias",      "PostFX",   "AntiAlias",        "1",   0, 0 },
    { "centurionSharpen",        "PostFX",   "Sharpen",          "1",   0, 0 },
    { "centurionSharpenAmount",  "PostFX",   "SharpenAmount",    "0.6", 0.0f, 1.5f },
    { "centurionToneMap",        "PostFX",   "ToneMap",          "1",   0, 0 },
    { "centurionColorGrade",     "PostFX",   "ColorGrade",       "1",   0, 0 },
    { "centurionBloom",          "PostFX",   "Bloom",            "1",   0, 0 },
    { "centurionBloomAmount",    "PostFX",   "BloomAmount",      "0.5", 0.0f, 1.5f },
    { "centurionAutoExposure",   "PostFX",   "AutoExposure",     "1",   0, 0 },
};
static const int kOpts = sizeof(g_opts) / sizeof(g_opts[0]);

static char  g_dir[MAX_PATH];
static char  g_ini[MAX_PATH];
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
            ((CVarRegister_t)kCVarRegister)(g_opts[i].cvar, 0, 0x10, g_opts[i].last, NULL, 4, 0, 1, 0);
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
