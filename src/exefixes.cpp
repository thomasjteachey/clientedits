// exefixes.cpp - small Wow.exe fixes from St0ny's AIO WoW EXE Patcher (MIT,
// github.com/Raz0r1337/St0nys-AIO-WoW-EXE-Patcher, apply_patches.ps1), done
// from this DLL at start-up instead of by rewriting Wow.exe. Every site is
// checked byte for byte first; a mismatch leaves that one fix off and logs it.
// The ini section is [ExeFixes]; the Centurion Graphics pages set it through
// gfxoptions.cpp's CVars.
//
// LightsStay (patcher "lightstay", St0ny)
//   A point light hangs on a model (torch, brazier, spell). Its time stamp
//   (light +4) is only set when the model is drawn this frame (0x828B9C), and
//   the light query 0x81E400 switches off every light with a stale stamp (the
//   `je` at 0x81E548, else SetEnabled(0)): turn the camera away from a torch
//   and the figure beside it loses its light too. je -> jmp keeps the light on
//   at its last position. A model that goes away unregisters its own lights
//   (0x824D30), so none are left behind. Live.
//
// SolidZoom (patcher "notransparency", Alastor StrixEfuartus)
//   0x737441 `mov [esi+0xCB], dl` stores the fade the camera computes for the
//   model it is closest to; six NOPs keep your character solid however close
//   the camera comes. Live (a character faded at the moment it is switched on
//   stays so until the camera moves back out).
//
// IconSnap (patcher "iconsnap", tb, ported by St0ny)
//   Text can carry icons (|T..|t: raid markers, coins, quest marks). Their
//   size and place are worked out in fractional pixels, so with a scaled font
//   they land between pixels and blur. After ParseEmbeddedTexture (0x6C0E80,
//   cdecl: text, info, height, scale, font height), when it succeeded and the
//   height is not the font's own: height [info+18h] and width [info+1Ch] are
//   rounded to whole pixels (at least 1), the offsets [info+20h] / [info+24h]
//   to whole pixels. Live (the hook stays; the switch is read per call).
//
// HDPortraits (patcher "hdportraits", St0ny after Badgermilk0)
//   Unit frames draw the unit's 3D model into a 64x64 texture. The texture
//   (0x4B8C80 called from 0x6180E8, 0x4B9200 from 0x619B72) is made SIZE x
//   SIZE, the two reads of the size (0x616E09 `mov eax, 64`, 0x619FAE
//   `mov edi, 64`) say SIZE, and the round alpha mask builder 0x6176A0 (size
//   in eax, returns a {flags, count, bytes} block) answers SIZE with our own
//   mask. Start-up only: textures made at 64 must not meet a 256 mask.
//
// HDFonts (Lexara, github.com/Stormhand-dev/Lexara---HD-Font-Renderer-for-WoW-3.3.5,
// GPL-3.0; built from its 1.0.3 source with the static runtime)
//   A separate DLL that draws the game's text with multi-channel signed
//   distance fields. client-tweaks.zip carries it in Lexara\ (lexara.dll,
//   skia.dll, its licence and where its source is); this only LoadLibrary's
//   it, as St0ny's "Lexara loader" patch does. It hooks the game's font code
//   (0x6C3FC0..0x6C8CC0), the client's FreeType (0x991050..0x993370) and the
//   device creation 0x682CB0, none of which this DLL touches. Not loaded when
//   the font renderer is already hooked (a Lexara installed as dsound.dll or
//   version.dll).
//   Live: Lexara has to be loaded at start-up (it learns each font when the
//   game opens it), so it is loaded whether HDFonts is on or off ([ExeFixes]
//   LoadLexara = 0 keeps it out entirely), and our build exports
//   Lexara_SetEnabled: off, it answers "no HD font" for every face and the
//   game draws its own glyphs. The centurionHDFonts CVar's change callback (a
//   jmp in the int3 run after 0x6C5E51, see kHdThunk) flips it and then does
//   what the game does when the window is resized (0x6BE1DD): CGxFont::Reset
//   (0x6C3960) on every font in the list at [0xAD9AB4], which empties the
//   glyph cache and lays every string out again. Each string's Lexara bits
//   (m_flags +5Ch: 0x40000000 "needs HD geometry", top byte its atlas version)
//   are cleared first and, when switching on, the "needs" bit set again.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "exefixes.h"

// ------------------------------------------------------------------ addresses
static const DWORD kLightStale       = 0x0081E548;   // je +9 (stale light -> SetEnabled(0))
static const BYTE  kLightStaleOff[]  = { 0x74, 0x09 };
static const BYTE  kLightStaleOn[]   = { 0xEB, 0x09 };

static const DWORD kZoomFade         = 0x00737441;   // mov byte [esi+0xCB], dl
static const BYTE  kZoomFadeOff[]    = { 0x88, 0x96, 0xCB, 0x00, 0x00, 0x00 };
static const BYTE  kZoomFadeOn[]     = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };

static const DWORD kParseEmbedded    = 0x006C0E80;   // ParseEmbeddedTexture
static const BYTE  kParseEmbeddedSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x44 };

static const DWORD kTexLow           = 0x004B8C80;   // portrait render target (w = arg2, h = arg3)
static const DWORD kTexWrap          = 0x004B9200;   // portrait texture (w = arg1, h = arg2)
static const DWORD kSiteRT           = 0x006180E8;   // call kTexLow
static const DWORD kSiteTex          = 0x00619B72;   // call kTexWrap
static const DWORD kSiteRead         = 0x00616E09;   // mov eax, 64
static const DWORD kSiteMask         = 0x00619FAE;   // mov edi, 64
static const BYTE  kSiteReadSig[]    = { 0xB8, 0x40, 0x00, 0x00, 0x00 };
static const BYTE  kSiteMaskSig[]    = { 0xBF, 0x40, 0x00, 0x00, 0x00 };
static const DWORD kMaskFn           = 0x006176A0;   // mask builder, size in eax
static const BYTE  kMaskFnSig[]      = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x04, 0x05, 0x00, 0x00 };
static const DWORD kFontRenderBatch  = 0x006C53A0;   // CGxuFont render batch: Lexara's first detour
static const DWORD kFontList         = 0x00AD9AB4;   // first CGxFont; next = [font+4]
static const DWORD kFontReset        = 0x006C3960;   // CGxFont::Reset, thiscall
static const BYTE  kFontResetSig[]   = { 0x53, 0x56, 0x8B, 0xF1, 0xE8 };
// The HD fonts CVar callback must be inside Wow.exe's .text (fatal #134
// otherwise, see nametag.cpp): a jmp in the int3 run after `ret 4` at
// 0x6C5E51 (0x6C5E54..0x6C5E5F), which nothing else here uses.
static const DWORD kHdThunk          = 0x006C5E54;
static const BYTE  kHdThunkSig[]     = { 0xCC, 0xCC, 0xCC, 0xCC, 0xCC };

// ------------------------------------------------------------------ settings
static int  g_lightsStay  = 1;
static int  g_solidZoom   = 1;
static int  g_iconSnap    = 1;
static int  g_hdPortraits = 1;
static int  g_portraitSize = 256;
static int  g_hdFonts     = 1;        // on by default (owner, 2026-12-20)
static int  g_loadLexara  = 1;        // 0: never load Lexara (crash fallback)
static char g_dir[MAX_PATH];
static char g_ini[MAX_PATH];
static FILETIME g_iniTime;
static DWORD g_nextIni = 0;

// ------------------------------------------------------------------ state
static bool g_installed = false;
static bool g_lightOk = false, g_zoomOk = false, g_snapOk = false;
static bool g_lightOn = false, g_zoomOn = false;
typedef DWORD (__cdecl* Parse_t)(DWORD text, BYTE* info, DWORD height, DWORD scale, DWORD fontHeight);
static Parse_t g_parseReal = NULL;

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
    int len = _snprintf_s(line, sizeof(line), _TRUNCATE, "[exefixes pid%lu] %s\r\n", GetCurrentProcessId(), msg);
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
    if (!VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    return (const BYTE*)p + n <= (const BYTE*)mbi.BaseAddress + mbi.RegionSize;
}

static bool Is(DWORD at, const BYTE* sig, size_t n)
{
    return Readable((const void*)at, n) && memcmp((const void*)at, sig, n) == 0;
}

static bool Write(DWORD at, const void* bytes, size_t n)
{
    DWORD old;
    if (!VirtualProtect((void*)at, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy((void*)at, bytes, n);
    VirtualProtect((void*)at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)at, n);
    return true;
}

static DWORD CallTarget(DWORD site)
{
    if (!Readable((const void*)site, 5) || *(const BYTE*)site != 0xE8) return 0;
    return site + 5 + *(const LONG*)(site + 1);
}

static void Rel32(BYTE* at, DWORD atVa, DWORD to)   // at = the rel32 field, atVa = its address
{
    *(LONG*)at = (LONG)(to - (atVa + 4));
}

static bool IniTime(FILETIME& out)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(g_ini, GetFileExInfoStandard, &a)) return false;
    out = a.ftLastWriteTime;
    return true;
}

static void ReadLive()
{
    g_lightsStay = GetPrivateProfileIntA("ExeFixes", "LightsStay", 1, g_ini) != 0;
    g_solidZoom  = GetPrivateProfileIntA("ExeFixes", "SolidZoom", 1, g_ini) != 0;
    g_iconSnap   = GetPrivateProfileIntA("ExeFixes", "IconSnap", 1, g_ini) != 0;
}

void ExeFixes_LoadSettings(const char* dir)
{
    strcpy_s(g_dir, sizeof(g_dir), dir ? dir : "");
    _snprintf_s(g_ini, sizeof(g_ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);
    ReadLive();
    g_hdPortraits = GetPrivateProfileIntA("ExeFixes", "HDPortraits", 1, g_ini) != 0;
    int size = GetPrivateProfileIntA("ExeFixes", "PortraitSize", 256, g_ini);
    g_portraitSize = size < 64 ? 64 : size > 512 ? 512 : size;
    g_hdFonts = GetPrivateProfileIntA("ExeFixes", "HDFonts", 1, g_ini) != 0;
    g_loadLexara = GetPrivateProfileIntA("ExeFixes", "LoadLexara", 1, g_ini) != 0;
    IniTime(g_iniTime);
}

// ------------------------------------------------------------------ live switches
static void ApplyLive()
{
    if (g_lightOk && (g_lightsStay != 0) != g_lightOn) {
        if (Write(kLightStale, g_lightsStay ? kLightStaleOn : kLightStaleOff, 2)) {
            g_lightOn = g_lightsStay != 0;
            Log("lights stay on while off-screen: %s", g_lightOn ? "on" : "off");
        }
    }
    if (g_zoomOk && (g_solidZoom != 0) != g_zoomOn) {
        if (Write(kZoomFade, g_solidZoom ? kZoomFadeOn : kZoomFadeOff, 6)) {
            g_zoomOn = g_solidZoom != 0;
            Log("no character fade when zoomed in: %s", g_zoomOn ? "on" : "off");
        }
    }
}

void ExeFixes_Poll()
{
    if (!g_installed) return;
    DWORD now = GetTickCount();
    if ((int)(now - g_nextIni) < 0) return;
    g_nextIni = now + 1000;
    FILETIME t;
    if (!IniTime(t) || CompareFileTime(&t, &g_iniTime) == 0) return;
    g_iniTime = t;
    int snap = g_iconSnap;
    ReadLive();
    ApplyLive();
    if (snap != g_iconSnap)
        Log("sharp icons in text: %s", g_iconSnap ? "on" : "off");
}

// ------------------------------------------------------------------ icon snap
static float AsFloat(DWORD v) { float f; memcpy(&f, &v, 4); return f; }

static void SnapField(BYTE* info, int off, bool atLeastOne)
{
    float* f = (float*)(info + off);
    float r = floorf(*f + 0.5f);
    if (atLeastOne && !(r >= 1.0f)) r = 1.0f;
    *f = r;
}

static DWORD __cdecl ParseEmbedded_Hook(DWORD text, BYTE* info, DWORD height, DWORD scale, DWORD fontHeight)
{
    DWORD ok = g_parseReal(text, info, height, scale, fontHeight);
    if (g_iconSnap && (ok & 0xFF) && info && AsFloat(height) != AsFloat(fontHeight)) {
        __try {
            SnapField(info, 0x18, true);    // height
            SnapField(info, 0x1C, true);    // width
            SnapField(info, 0x20, false);   // x offset
            SnapField(info, 0x24, false);   // y offset
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    return ok;
}

static bool InstallIconSnap()
{
    if (!Is(kParseEmbedded, kParseEmbeddedSig, sizeof(kParseEmbeddedSig))) {
        Log("sharp icons: 0x%08X is not ParseEmbeddedTexture's prologue (another mod?); left stock", kParseEmbedded);
        return false;
    }
    BYTE* tramp = (BYTE*)VirtualAlloc(NULL, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tramp) return false;
    memcpy(tramp, kParseEmbeddedSig, 6);                       // push ebp; mov ebp, esp; sub esp, 0x44
    tramp[6] = 0xE9;
    Rel32(tramp + 7, (DWORD)(tramp + 7), kParseEmbedded + 6);
    FlushInstructionCache(GetCurrentProcess(), tramp, 16);
    g_parseReal = (Parse_t)tramp;

    BYTE jmp[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
    Rel32(jmp + 1, kParseEmbedded + 1, (DWORD)&ParseEmbedded_Hook);
    if (!Write(kParseEmbedded, jmp, sizeof(jmp))) {
        Log("sharp icons: could not patch 0x%08X; left stock", kParseEmbedded);
        return false;
    }
    return true;
}

// ------------------------------------------------------------------ HD portraits
static bool InstallHdPortraits(int size)
{
    if (CallTarget(kSiteRT) != kTexLow || CallTarget(kSiteTex) != kTexWrap ||
        !Is(kSiteRead, kSiteReadSig, 5) || !Is(kSiteMask, kSiteMaskSig, 5) ||
        !Is(kMaskFn, kMaskFnSig, sizeof(kMaskFnSig))) {
        Log("HD portraits: the portrait code is not the stock 3.3.5a bytes (another mod?); left at 64 px");
        return false;
    }

    // [slot 12 bytes][pad][mask N*N + 4 KB overread guard][code]
    const DWORD maskOff = 0x10;
    const DWORD maskLen = (DWORD)(size * size) + 0x1000;
    const DWORD codeOff = (maskOff + maskLen + 15) & ~15u;
    const DWORD total = codeOff + 64;
    BYTE* blk = (BYTE*)VirtualAlloc(NULL, total, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!blk) {
        Log("HD portraits: no memory for the mask; left at 64 px");
        return false;
    }
    // the round mask: 255 inside, a 1 px feathered edge, 0 outside
    BYTE* mask = blk + maskOff;
    double R = size / 2.0 - 1.0, c = (size - 1) / 2.0;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            double dx = x - c, dy = y - c;
            double a = floor((R - sqrt(dx * dx + dy * dy) + 0.5) * 255.0 + 0.5);
            mask[y * size + x] = (BYTE)(a < 0 ? 0 : a > 255 ? 255 : a);
        }
    *(DWORD*)(blk + 0) = 0;                       // flags
    *(DWORD*)(blk + 4) = (DWORD)(size * size);    // count
    *(DWORD*)(blk + 8) = (DWORD)mask;             // bytes

    BYTE* p = blk + codeOff;
    const DWORD caveA = (DWORD)p;
    // caveA: mov [esp+8], N; mov [esp+0Ch], N; jmp kTexLow
    *p++ = 0xC7; *p++ = 0x44; *p++ = 0x24; *p++ = 0x08; *(DWORD*)p = size; p += 4;
    *p++ = 0xC7; *p++ = 0x44; *p++ = 0x24; *p++ = 0x0C; *(DWORD*)p = size; p += 4;
    *p++ = 0xE9; Rel32(p, (DWORD)p, kTexLow); p += 4;
    const DWORD caveB = (DWORD)p;
    // caveB: mov [esp+4], N; mov [esp+8], N; jmp kTexWrap
    *p++ = 0xC7; *p++ = 0x44; *p++ = 0x24; *p++ = 0x04; *(DWORD*)p = size; p += 4;
    *p++ = 0xC7; *p++ = 0x44; *p++ = 0x24; *p++ = 0x08; *(DWORD*)p = size; p += 4;
    *p++ = 0xE9; Rel32(p, (DWORD)p, kTexWrap); p += 4;
    const DWORD detour = (DWORD)p;
    // detour: cmp eax, N; jne stock; mov eax, slot; ret; stock: <prologue>; jmp kMaskFn+9
    *p++ = 0x3D; *(DWORD*)p = size; p += 4;
    *p++ = 0x75; *p++ = 0x06;
    *p++ = 0xB8; *(DWORD*)p = (DWORD)blk; p += 4;
    *p++ = 0xC3;
    memcpy(p, kMaskFnSig, sizeof(kMaskFnSig)); p += sizeof(kMaskFnSig);
    *p++ = 0xE9; Rel32(p, (DWORD)p, kMaskFn + 9); p += 4;
    FlushInstructionCache(GetCurrentProcess(), blk, total);

    BYTE call[4], imm[4], hook[9] = { 0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90 };
    *(DWORD*)imm = (DWORD)size;
    Rel32(hook + 1, kMaskFn + 1, detour);
    bool ok = true;
    Rel32(call, kSiteRT + 1, caveA);
    ok = ok && Write(kSiteRT + 1, call, 4);
    Rel32(call, kSiteTex + 1, caveB);
    ok = ok && Write(kSiteTex + 1, call, 4);
    ok = ok && Write(kSiteRead + 1, imm, 4);
    ok = ok && Write(kSiteMask + 1, imm, 4);
    ok = ok && Write(kMaskFn, hook, sizeof(hook));
    if (!ok) Log("HD portraits: a write failed part way (VirtualProtect); portraits may be wrong this session");
    return ok;
}

// ------------------------------------------------------------------ HD fonts
typedef void (__cdecl* LexSet_t)(int on);
static LexSet_t g_lexSet = NULL;      // NULL: no switchable Lexara of ours
static bool g_hdThunk = false;

static bool FontLinkOk(DWORD p) { return p && !(p & 1); }

// The game's own window-resize reset over every font, Lexara bits cleared.
static int ResetAllFonts(bool hd)
{
    int fonts = 0;
    __try {
        for (DWORD f = *(DWORD*)kFontList; FontLinkOk(f); f = *(DWORD*)(f + 4)) {
            const DWORD link = *(DWORD*)(f + 8);
            for (DWORD s = *(DWORD*)(f + 0x10); FontLinkOk(s); s = *(DWORD*)(s + link + 4))
                *(DWORD*)(s + 0x5C) &= 0x00FFFFFF;
            ((void (__fastcall*)(DWORD, DWORD))kFontReset)(f, 0);
            if (hd)
                for (DWORD s = *(DWORD*)(f + 0x10); FontLinkOk(s); s = *(DWORD*)(s + link + 4))
                    *(DWORD*)(s + 0x5C) |= 0x40000000;
            ++fonts;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    return fonts;
}

// centurionHDFonts' change callback (also called once when it is registered).
// Returns true, "accept the value", like the client's own callbacks.
static bool __cdecl HDFontsChanged(void* cvar, void* a, const char* newValue, int userArg)
{
    (void)cvar; (void)a; (void)userArg;
    if (!newValue || !*newValue) return true;
    const int on = newValue[0] != '0';
    if (on == g_hdFonts) return true;
    g_hdFonts = on;
    if (!g_lexSet) {
        Log("HD fonts -> %d (Lexara not switchable here; takes effect at the next start)", on);
        return true;
    }
    g_lexSet(on);
    const int n = ResetAllFonts(on != 0);
    if (n < 0) Log("HD fonts -> %d: fault walking the font list; text may look odd until a restart", on);
    else Log("HD fonts -> %d, %d fonts rebuilt", on, n);
    return true;
}

void* ExeFixes_HDFontsCallback()
{
    return g_hdThunk ? (void*)kHdThunk : NULL;
}

static const char* LoadLexara()
{
    if (!g_loadLexara) return "not loaded (LoadLexara = 0)";
    if (Readable((const void*)kFontRenderBatch, 1) && *(const BYTE*)kFontRenderBatch == 0xE9)
        return "already hooked (another Lexara?), ours not loaded";
    char path[MAX_PATH];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "%sLexara\\lexara.dll", g_dir);
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) return "Lexara\\lexara.dll missing";
    // Its own folder first for skia.dll.
    HMODULE h = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h) {
        Log("HD fonts: LoadLibrary(%s) failed, error %lu", path, GetLastError());
        return "failed to load";
    }
    if (*(const BYTE*)kFontRenderBatch != 0xE9) return "loaded, but the font code is not hooked";
    g_lexSet = (LexSet_t)GetProcAddress(h, "Lexara_SetEnabled");
    if (!g_lexSet) return g_hdFonts ? "on (an old lexara.dll: no live switch)" : "loaded, on (an old lexara.dll cannot be switched off)";
    g_lexSet(g_hdFonts);
    if (!Is(kFontReset, kFontResetSig, sizeof(kFontResetSig)))
        Log("HD fonts: 0x%08X is not CGxFont::Reset; switching needs a restart", kFontReset);
    else if (!Is(kHdThunk, kHdThunkSig, sizeof(kHdThunkSig)))
        Log("HD fonts: 0x%08X is not int3 padding; switching needs a restart", kHdThunk);
    else {
        BYTE jmp[5] = { 0xE9 };
        Rel32(jmp + 1, kHdThunk + 1, (DWORD)&HDFontsChanged);
        g_hdThunk = Write(kHdThunk, jmp, 5);
    }
    return g_hdFonts ? (g_hdThunk ? "on (live switch)" : "on") : (g_hdThunk ? "off (live switch)" : "off");
}

// ------------------------------------------------------------------ install
void ExeFixes_Install()
{
    if (g_installed) return;
    g_installed = true;
    g_lightOk = Is(kLightStale, kLightStaleOff, 2) || Is(kLightStale, kLightStaleOn, 2);
    g_lightOn = Is(kLightStale, kLightStaleOn, 2);      // a patched Wow.exe already has it
    if (!g_lightOk) Log("lights stay on: 0x%08X is not the stock `je`; left alone", kLightStale);
    g_zoomOk = Is(kZoomFade, kZoomFadeOff, 6) || Is(kZoomFade, kZoomFadeOn, 6);
    g_zoomOn = Is(kZoomFade, kZoomFadeOn, 6);
    if (!g_zoomOk) Log("solid zoom: 0x%08X is not the stock fade store; left alone", kZoomFade);
    ApplyLive();
    g_snapOk = InstallIconSnap();
    bool hd = g_hdPortraits && InstallHdPortraits(g_portraitSize);
    Log("HD fonts (Lexara): %s", LoadLexara());
    Log("installed: LightsStay %d%s, SolidZoom %d%s, IconSnap %d%s, HDPortraits %d (%s)",
        g_lightsStay, g_lightOk ? "" : " (unavailable)", g_solidZoom, g_zoomOk ? "" : " (unavailable)",
        g_iconSnap, g_snapOk ? "" : " (unavailable)", g_hdPortraits,
        hd ? "on" : g_hdPortraits ? "unavailable" : "off");
    if (hd) Log("HD portraits: unit-frame portraits render at %d px", g_portraitSize);
}
