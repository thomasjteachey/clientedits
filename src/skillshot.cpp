// skillshot.cpp - a League-style skillshot arrow instead of the round ground
// reticle, for the spells in [SkillShot] Spells (Frost mage Snowball 81600:
// a ball that rolls 30 yd from the mage toward the clicked point; Marksmanship
// Sniper Shot 81542-81545: an arrow that flies the hunter's full range).
//
// HOW THE STOCK RETICLE IS DRAWN (Wow.exe 3.3.5a 12340, read statically 2026-12-04)
// ---------------------------------------------------------------------------
//   0x004FAE35  world init loop: TextureCreate 0x4B9760(name, flags, &status, 1)
//               for the two names in the table at 0xAC799C:
//                 Interface\SpellShadow\Spell-Shadow-Acceptable.blp   -> [0xB74350]
//                 Interface\SpellShadow\Spell-Shadow-Unacceptable.blp -> [0xB74354]
//   0x004FA3D0  world teardown loop: HandleClose 0x47BF30 on both, then 0.
//   0x004F66C0  each frame while a ground-target spell is pending
//               ([0xD3F4E4] = the pending cast; +0x20 spell id, +0x10/+0x14 caster
//               guid): cursor point -> [0xB74380] x/y/z, [0xAC79A4] = 0 in range,
//               1 out of range, 3 hidden; radius from the spell -> [0xB74370].
//   0x004F8A40  DrawSpellShadow (called twice a frame, 0x4F9130 / 0x4F91CC, only
//               while [0xAC79A4] < 2): GxTex = 0x4B6CB0([0xB74350 + 4*idx], 0, 0),
//               box = cursor +-radius in x/y, +-2 yd in z, RsSet(0x15 = stage-0
//               texture, GxTex) 0x685F50, then
//   0x004F8CEB    call 0x7E4370(box*, color*, extra*=0, 0.5f, pass, 5, 0.4f)
//   0x007E4370  terrain decal: 0x7E2D60(&stage0, &stage1, box, extra, f, 0) builds
//               the texture matrices (stage 0 = the image, row vectors:
//               uv = (p - centre) * A [* extra] + 0.5; stage 1 = a height fade
//               over the box's z), sets them (0x616A30) and draws the terrain
//               chunks under the box (0x7E3E80).
//
// THE ARROW
// ---------
// Three call sites are re-pointed (5-byte rel32 each, verified first):
//   0x4FAE59 TextureCreate  - also create our two arrow textures (only when SFile
//                             finds them), with the stock call's flags
//   0x4FA3DB HandleClose    - release them with the stock pair
//   0x4F8CEB the decal draw - when the pending spell is in the list and its
//                             arrow texture is ready: swap the stage-0 texture,
//                             replace the box with a square on the arrow's
//                             midpoint, and pass an extra matrix that turns and
//                             stretches the image along caster -> cursor
//                             (skillshot_math.h). Anything else: stock call.
// Out of range (idx 1) uses the red arrow, like the stock red circle.
//
// SPELL LIST: spell[:yards|R[:texture[:L]]]
//   R        the arrow is as long as the spell's max range as the client itself
//            computes it, spellmods included (Hawk Eye = op 5 SPELLMOD_RANGE):
//            0x00802C30 __cdecl(CGUnit* caster, spellId, float* min, float* max,
//            target) copies the record and calls 0x801650 -> 0x7FF480, whose
//            tail (0x7FF737) applies op 5 via 0x7FD970 - the value the cast
//            path's range test (0x803850) uses.
//   texture  its own pair, Interface\SpellShadow\<name>-{Acceptable,
//            Unacceptable}.blp; the [SkillShot] Texture key is the default.
//   L        a line: the art is stretched across the arrow independently of
//            its length, to a half-width = the spell's effect radius
//            (EffectRadiusIndex -> SpellRadius.dbc) from the client's own
//            0x008019C0 (the stock circle's radius, radius spellmods included).
//            The server's spell_hun_sniper_shot uses the same radius as the hit
//            half-width, so one DBC field sets both. Art contract for a line:
//            skillshot_math.h kLineHalfV.
// Sniper Shot = 81542..81545:R:SkillShot-Line:L.
//
// BEYOND MAX RANGE (2026-12-09): every listed spell is a set-distance shot, so
// the clicked point only gives the direction. A click past the spell's max
// range (0x802C30, spellmods included) is pulled in along caster -> point to
// 0.5 yd inside it before the client stores it, and the cast goes toward the
// reticle instead of failing "Out of range". Hooked: the left-click pick's
// call 0x52737A -> 0x80C340(pick*), which copies pick+8/+C/+10 (x, y, z; the
// transport guid at +0) into the pending cast when [0xD3F4E0] wants a dest
// (bit 0x40). The arrow also stays the "acceptable" art out there. The server
// does the same for spells with SPELL_ATTR0_CU_SKILLSHOT (Spell::
// ClampSkillshotDest), so a client without this DLL still casts.
//
// The textures ship in patch-enUS-A as Interface\SpellShadow\SkillShot-Arrow-
// {Acceptable,Unacceptable}.blp, next to the stock reticle art. A loose copy
// under Interface\AddOns was NOT found by the loader (test 2026-12-04: the
// whole ground went placeholder-green), so each file is looked up through
// SFile first; a missing one leaves the stock circle.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "goeditor.h"
#include "skillshot.h"
#include "skillshot_math.h"

// ------------------------------------------------------------------ client ABI
static const DWORD kSiteTexCreate  = 0x004FAE59;
static const DWORD kTexCreate      = 0x004B9760;
static const BYTE  kTexCreateCtx[] = { 0x8B, 0x83, 0x9C, 0x79, 0xAC, 0x00,   // mov eax, [ebx+0xAC799C]
                                       0x6A, 0x01, 0x8D, 0x4D, 0xEC, 0x51, 0x52, 0x50 };
static const DWORD kTexCreateCtxAt = 0x004FAE4B;

static const DWORD kSiteTexClose   = 0x004FA3DB;
static const DWORD kTexClose       = 0x0047BF30;
static const BYTE  kTexCloseCtx[]  = { 0x8B, 0x86, 0x50, 0x43, 0xB7, 0x00,   // mov eax, [esi+0xB74350]
                                       0x3B, 0xC3, 0x74, 0x09, 0x50 };
static const DWORD kTexCloseCtxAt  = 0x004FA3D0;

static const DWORD kSiteDecal      = 0x004F8CEB;
static const DWORD kDecal          = 0x007E4370;
static const BYTE  kDecalSig[]     = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00 };

static const DWORD kMatBuild       = 0x007E2D60;
static const BYTE  kMatBuildSig[]  = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0xA4, 0x01, 0x00, 0x00 };
static const DWORD kGetGxTex       = 0x004B6CB0;
static const BYTE  kGetGxTexSig[]  = { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x75, 0x08, 0x85, 0xF6 };
static const DWORD kRsSet          = 0x00685F50;
static const BYTE  kRsSetSig[]     = { 0x55, 0x8B, 0xEC, 0x57, 0x8B, 0xF9, 0x83, 0xBF, 0x58, 0x0F, 0x00, 0x00, 0x00 };
static const DWORD kSFileOpen      = 0x00424B50;  // stdcall(archive=0, name, flags, HANDLE* out) -> ok
static const BYTE  kSFileOpenSig[] = { 0x55, 0x8B, 0xEC, 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF };
static const DWORD kSFileClose     = 0x00422910;  // stdcall(HANDLE)
static const BYTE  kSFileCloseSig[] = { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x75, 0x08, 0x85, 0xF6 };
static const DWORD kRangeById      = 0x00802C30;  // cdecl(caster, spellId, float* min, float* max, target)
static const BYTE  kRangeByIdSig[] = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0xA8, 0x02, 0x00, 0x00 };
static const DWORD kPendingRadius  = 0x008019C0;  // cdecl() -> st0: the pending spell's effect radius
static const BYTE  kPendingRadiusSig[] = { 0x55, 0x8B, 0xEC, 0xA1, 0xE4, 0xF4, 0xD3, 0x00 };
static const DWORD kObjectPtr      = 0x004D4DB0;
static const DWORD kSiteStorePoint = 0x0052737A;  // call StorePickPoint in the left-click pick
static const DWORD kStorePoint     = 0x0080C340;  // cdecl(pick*) -> bool
static const BYTE  kStorePointSig[] = { 0x55, 0x8B, 0xEC, 0xA1, 0xE4, 0xF4, 0xD3, 0x00 };
static const BYTE  kObjectPtrSig[] = { 0x55, 0x8B, 0xEC, 0x64, 0x8B, 0x0D, 0x2C };

#define kTexNameTable  ((const char**)0x00AC799C)  // [0] = Spell-Shadow-Acceptable
#define kStockTex      ((DWORD*)0x00B74350)        // [0], [1] texture handles
#define kPendingCast   (*(BYTE**)0x00D3F4E4)
#define kShadowIdx     (*(int*)0x00AC79A4)         // 0 ok, 1 out of range, 3 hidden
#define kCursorPos     ((const float*)0x00B74380)
#define kNeedPoint     (*(DWORD*)0x00D3F4E0)       // 0x20 src, 0x40 dest still wanted
#define kGxDevice      (*(void**)0x00C5DF88)
static const int   kCast_SpellId  = 0x20;
static const int   kCast_CasterLo = 0x10;
static const int   kCast_CasterHi = 0x14;
static const int   kRsTexture0    = 0x15;
static const DWORD kUnit_PosX     = 0x798;         // x, y, z, facing at +0x7A4
static const DWORD kTypeMaskUnit  = 0x08;

typedef DWORD (__cdecl*    TexCreate_t)(const char* name, DWORD flags, void* status, DWORD a4);
typedef void  (__cdecl*    TexClose_t)(DWORD h);
typedef void  (__cdecl*    Decal_t)(SkillShotBox* box, DWORD* color, float* extra,
                                    float f4, DWORD pass, DWORD n6, float f7);
typedef void  (__cdecl*    MatBuild_t)(float* stage0, float* stage1, SkillShotBox* box,
                                       float* extra, float f, DWORD zero);
typedef void* (__cdecl*    GetGxTex_t)(DWORD h, DWORD a, DWORD b);
typedef void  (__thiscall* RsSet_t)(void* dev, int state, void* value);
typedef int   (__stdcall*  SFileOpen_t)(void* archive, const char* name, DWORD flags, void** out);
typedef int   (__stdcall*  SFileClose_t)(void* h);
typedef void  (__cdecl*    RangeById_t)(void* caster, int spellId, float* minRange, float* maxRange, void* target);
typedef float (__cdecl*    PendingRadius_t)();
typedef bool  (__cdecl*    StorePoint_t)(BYTE* pick);
typedef void* (__cdecl*    ObjectPtr_t)(DWORD lo, DWORD hi, DWORD typeMask, const char* file, int line);

static const TexCreate_t pTexCreate = (TexCreate_t)kTexCreate;
static const TexClose_t  pTexClose  = (TexClose_t) kTexClose;
static const Decal_t     pDecal     = (Decal_t)    kDecal;
static const MatBuild_t  pMatBuild  = (MatBuild_t) kMatBuild;
static const GetGxTex_t  pGetGxTex  = (GetGxTex_t) kGetGxTex;
static const RsSet_t     pRsSet     = (RsSet_t)    kRsSet;
static const ObjectPtr_t pObjectPtr = (ObjectPtr_t)kObjectPtr;
static const RangeById_t pRangeById = (RangeById_t)kRangeById;
static const PendingRadius_t pPendingRadius = (PendingRadius_t)kPendingRadius;
static const StorePoint_t pStorePoint = (StorePoint_t)kStorePoint;
static const SFileOpen_t  pSFileOpen  = (SFileOpen_t) kSFileOpen;
static const SFileClose_t pSFileClose = (SFileClose_t)kSFileClose;

// --------------------------------------------------------------- settings
static const int kMaxSpells = 16;
static const int kMaxTex = 4;
static int   g_enabled = 1;
static int   g_debug   = 0;
static int   g_spellId[kMaxSpells];
static float g_spellLen[kMaxSpells];   // yards; 0 = the spell's own max range
static int   g_spellTex[kMaxSpells];   // index into g_texBase
static bool  g_spellLine[kMaxSpells];  // width from the spell's effect radius
static int   g_spellCount = 0;
static float g_zPad = 5.0f;
static char  g_texBase[kMaxTex][MAX_PATH]; // client-relative, without "-Acceptable.blp"
static int   g_texCount = 1;
static char  g_dir[MAX_PATH];

static DWORD g_arrowTex[kMaxTex][2];   // [texture][0 ok, 1 out of range]; 0 = none
static bool  g_installed = false;

// ------------------------------------------------------------------- logging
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

    char line[600];
    int len = _snprintf_s(line, sizeof(line), _TRUNCATE,
                          "[skillshot pid%lu] %s\r\n", GetCurrentProcessId(), msg);
    if (len < 0) return;

    HANDLE h = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w = 0;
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

static void PatchCall(DWORD site, void* to)
{
    DWORD old = 0;
    if (!VirtualProtect((void*)site, 5, PAGE_EXECUTE_READWRITE, &old))
        return;
    *(LONG*)(site + 1) = (LONG)((DWORD)to - (site + 5));
    VirtualProtect((void*)site, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, 5);
}

static void TexPath(int t, int i, char* out, size_t n)
{
    _snprintf_s(out, n, _TRUNCATE, "%s-%s.blp", g_texBase[t], i ? "Unacceptable" : "Acceptable");
}

// Asks the client's own file layer (the MPQs, as the texture loader will), so a
// missing file never becomes the loader's 8x8 green placeholder (0x4B6920,
// colour 0xFF00FF00 at 0xAC3354) projected over the whole terrain - which is
// what the first test build drew when the BLP sat loose under Interface\AddOns.
static bool TexInGame(int t, int i)
{
    char rel[MAX_PATH];
    TexPath(t, i, rel, sizeof(rel));
    void* h = NULL;
    if (!pSFileOpen(NULL, rel, 0, &h) || !h)
        return false;
    pSFileClose(h);
    return true;
}

// ------------------------------------------------------------- texture hooks
static DWORD __cdecl TexCreateHook(const char* name, DWORD flags, void* status, DWORD a4)
{
    DWORD const h = pTexCreate(name, flags, status, a4);
    if (name == kTexNameTable[0]) {          // the first pass of the stock loop
        for (int t = 0; t < g_texCount; ++t) {
            for (int i = 0; i < 2; ++i) {
                if (g_arrowTex[t][i])
                    continue;
                char rel[MAX_PATH];
                TexPath(t, i, rel, sizeof(rel));
                if (!TexInGame(t, i)) {
                    Log("%s is not in the client's archives - stock reticle", rel);
                    continue;
                }
                g_arrowTex[t][i] = pTexCreate(rel, flags, status, a4);
                if (g_debug)
                    Log("created %s -> 0x%08X", rel, g_arrowTex[t][i]);
            }
        }
    }
    return h;
}

static void __cdecl TexCloseHook(DWORD h)
{
    bool const first = (h == kStockTex[0]);  // the loop zeroes it after this call
    pTexClose(h);
    if (first) {
        for (int t = 0; t < kMaxTex; ++t) {
            for (int i = 0; i < 2; ++i) {
                if (g_arrowTex[t][i]) {
                    pTexClose(g_arrowTex[t][i]);
                    g_arrowTex[t][i] = 0;
                }
            }
        }
    }
}

// ---------------------------------------------------------------- the arrow
// The list entry for the spell, or -1.
static int SpellEntry(int spellId)
{
    for (int i = 0; i < g_spellCount; ++i)
        if (g_spellId[i] == spellId)
            return i;
    return -1;
}

// The entry's length in yards: fixed, or the spell's max range with the
// caster's spellmods (Hawk Eye) as the client computes it.
static float SpellLength(int entry, void* unit)
{
    if (g_spellLen[entry] > 0.0f)
        return g_spellLen[entry];
    float minRange = 0.0f, maxRange = 0.0f;
    pRangeById(unit, g_spellId[entry], &minRange, &maxRange, NULL);
    return (maxRange > 1.0f && maxRange <= 100.0f) ? maxRange : 0.0f;
}

// Half-width in yards for a line entry: the pending spell's effect radius
// (EffectRadiusIndex -> SpellRadius.dbc, radius spellmods included) from the
// client's own 0x8019C0, the value the stock circle would use. 0 = no radius
// in the DBC; the stock code then uses 1.3889, and so does this.
static float LineHalfWidth()
{
    float w = pPendingRadius();
    if (!(w > 0.0f))
        w = 1.3889f;
    if (w < kMinLineHalfWidth) w = kMinLineHalfWidth;
    if (w > 10.0f) w = 10.0f;
    return w;
}

// The caster's x, y, z and facing (and its CGUnit), or false.
static bool CasterPos(BYTE* cast, float* out, void** unitOut)
{
    if (!Readable(cast, kCast_SpellId + 4))
        return false;
    DWORD const lo = *(DWORD*)(cast + kCast_CasterLo);
    DWORD const hi = *(DWORD*)(cast + kCast_CasterHi);
    if (!lo && !hi)
        return false;
    BYTE* unit = (BYTE*)pObjectPtr(lo, hi, kTypeMaskUnit, __FILE__, __LINE__);
    if (!unit || !Readable(unit + kUnit_PosX, 16))
        return false;
    memcpy(out, unit + kUnit_PosX, 16);
    *unitOut = unit;
    return true;
}

static void __cdecl DecalHook(SkillShotBox* box, DWORD* color, float* extra,
                              float f4, DWORD pass, DWORD n6, float f7)
{
    BYTE* const cast = kPendingCast;
    int const idx = kShadowIdx;
    int const spellId = cast && !extra && (idx == 0 || idx == 1) && Readable(cast + kCast_SpellId, 4)
        ? *(int*)(cast + kCast_SpellId) : 0;
    if (GOEditor_ReplacesGroundReticle(spellId))
        return;
    int const entry = g_installed && spellId ? SpellEntry(spellId) : -1;
    // Set distance: past max range the cast still goes, so keep the "acceptable" art.
    DWORD const tex = entry >= 0 ? g_arrowTex[g_spellTex[entry]][0] : 0;
    float caster[4];
    void* unit = NULL;
    if (tex && CasterPos(cast, caster, &unit)) {
        float const length = SpellLength(entry, unit);
        void* const gx = length > 0.0f ? pGetGxTex(tex, 0, 0) : NULL;
        if (gx) {                           // not loaded yet: stock circle this frame
            float dx = kCursorPos[0] - caster[0];
            float dy = kCursorPos[1] - caster[1];
            float d = sqrtf(dx * dx + dy * dy);
            if (d < 0.25f) {                // cursor on the caster: use the facing
                dx = cosf(caster[3]);
                dy = sinf(caster[3]);
                d = 1.0f;
            }
            dx /= d; dy /= d;
            float zLo = caster[2] < kCursorPos[2] ? caster[2] : kCursorPos[2];
            float zHi = caster[2] < kCursorPos[2] ? kCursorPos[2] : caster[2];
            SkillShotBox ours;
            float Tu = 0.0f, Tv = 0.0f, width = 0.0f;
            if (g_spellLine[entry]) {
                width = LineHalfWidth();
                SkillShot_LineBox(caster[0], caster[1], dx, dy, length, width,
                                  zLo - g_zPad, zHi + g_zPad, &ours, &Tu, &Tv);
            } else {
                SkillShot_Box(caster[0], caster[1], dx, dy, length,
                              zLo - g_zPad, zHi + g_zPad, &ours, &Tu);
                Tv = Tu;
            }
            float A[16], B[16], E[16];
            pMatBuild(A, B, &ours, NULL, f4, 0);
            if (SkillShot_Extra(A, dx, dy, Tu, Tv, E)) {
                pRsSet(kGxDevice, kRsTexture0, gx);
                if (g_debug) {
                    static DWORD last;
                    DWORD const now = GetTickCount();
                    if (now - last > 1000) {
                        last = now;
                        Log("arrow idx %d from (%.1f %.1f %.1f) dir (%.3f %.3f) len %.1f width %.2f "
                            "box x %.1f..%.1f y %.1f..%.1f z %.1f..%.1f A [%.4f %.4f / %.4f %.4f]",
                            idx, caster[0], caster[1], caster[2], dx, dy, length, width,
                            ours.minX, ours.maxX, ours.minY, ours.maxY, ours.minZ, ours.maxZ,
                            A[0], A[1], A[4], A[5]);
                    }
                }
                pDecal(&ours, color, E, f4, pass, n6, f7);
                return;
            }
        }
    }
    pDecal(box, color, extra, f4, pass, n6, f7);
}

// A click past a listed spell's max range: the same direction, 0.5 yd inside it,
// at the caster's height (the shot only takes the heading; see the top of the file).
static bool __cdecl StorePointHook(BYTE* pick)
{
    BYTE* const cast = kPendingCast;
    if (cast && (kNeedPoint & 0x60) == 0x40 && Readable(pick, 0x18) &&
        !*(DWORD*)pick && !*(DWORD*)(pick + 4) && Readable(cast + kCast_SpellId, 4)) {
        int const entry = SpellEntry(*(int*)(cast + kCast_SpellId));
        float caster[4];
        void* unit = NULL;
        if (entry >= 0 && CasterPos(cast, caster, &unit)) {
            float minRange = 0.0f, maxRange = 0.0f;
            pRangeById(unit, g_spellId[entry], &minRange, &maxRange, NULL);
            float const keep = maxRange - 0.5f;
            float const* p = (const float*)(pick + 8);
            float dx = p[0] - caster[0], dy = p[1] - caster[1], dz = p[2] - caster[2];
            if (keep > 1.0f && keep < 200.0f && dx * dx + dy * dy + dz * dz > keep * keep) {
                float const flat = sqrtf(dx * dx + dy * dy);
                float const k = flat > keep ? keep / flat : 1.0f;
                BYTE copy[0x18];
                memcpy(copy, pick, sizeof(copy));
                float* q = (float*)(copy + 8);
                q[0] = caster[0] + dx * k;
                q[1] = caster[1] + dy * k;
                q[2] = caster[2];
                if (g_debug)
                    Log("clamped click (%.1f %.1f %.1f) -> (%.1f %.1f %.1f), max %.1f",
                        p[0], p[1], p[2], q[0], q[1], q[2], maxRange);
                return pStorePoint(copy);
            }
        }
    }
    return pStorePoint(pick);
}

// ------------------------------------------------------------------ settings
// Snowball 81600 and Tidal Wave 81803: 30 yd. Sniper Shot 81542-81545: the
// hunter's range (Hawk Eye), a thin gold line as wide as the spell's radius.
static const char kDefaultSpells[] =
    "81600:30,81803:30,"
    "81542:R:SkillShot-Line:L,81543:R:SkillShot-Line:L,"
    "81544:R:SkillShot-Line:L,81545:R:SkillShot-Line:L";

// Texture slot for a name from the spell list (slot 0 = [SkillShot] Texture).
// A bare name lives under Interface\SpellShadow\.
static int TexSlot(const char* name, size_t n)
{
    char full[MAX_PATH];
    if (memchr(name, '\\', n))
        _snprintf_s(full, sizeof(full), _TRUNCATE, "%.*s", (int)n, name);
    else
        _snprintf_s(full, sizeof(full), _TRUNCATE, "Interface\\SpellShadow\\%.*s", (int)n, name);
    for (int t = 0; t < g_texCount; ++t)
        if (_stricmp(g_texBase[t], full) == 0)
            return t;
    if (g_texCount >= kMaxTex)
        return 0;
    strcpy_s(g_texBase[g_texCount], MAX_PATH, full);
    return g_texCount++;
}

// spell[:yards|R[:texture[:L]]], comma separated (see the top of this file).
static void ParseSpells(const char* s)
{
    g_spellCount = 0;
    while (s && *s && g_spellCount < kMaxSpells) {
        char* end = NULL;
        long id = strtol(s, &end, 10);
        if (end == s) { ++s; continue; }
        float len = 30.0f;
        int tex = 0;
        bool line = false;
        s = end;
        if (*s == ':') {
            ++s;
            if (*s == 'R' || *s == 'r') {
                len = 0.0f;
                ++s;
            } else {
                len = (float)strtod(s, &end);
                s = end;
            }
            if (*s == ':') {
                const char* name = ++s;
                while (*s && *s != ',' && *s != ':' && *s != ' ') ++s;
                if (s > name)
                    tex = TexSlot(name, (size_t)(s - name));
                if (*s == ':' && (s[1] == 'L' || s[1] == 'l')) {
                    line = true;
                    s += 2;
                }
            }
        }
        if (id > 0 && (len == 0.0f || (len > 1.0f && len <= 100.0f))) {
            g_spellId[g_spellCount] = (int)id;
            g_spellLen[g_spellCount] = len;
            g_spellTex[g_spellCount] = tex;
            g_spellLine[g_spellCount] = line;
            ++g_spellCount;
        }
        while (*s && *s != ',') ++s;
        if (*s == ',') ++s;
    }
}

void SkillShot_LoadSettings(const char* dir)
{
    strcpy_s(g_dir, sizeof(g_dir), dir ? dir : "");
    char ini[MAX_PATH];
    _snprintf_s(ini, sizeof(ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);

    g_enabled = GetPrivateProfileIntA("SkillShot", "Enabled", 1, ini);
    g_debug   = GetPrivateProfileIntA("SkillShot", "Debug",   0, ini);

    char buf[1024];
    // Slot 0 first: the spell list may add more after it.
    GetPrivateProfileStringA("SkillShot", "Texture",
                             "Interface\\SpellShadow\\SkillShot-Arrow",
                             g_texBase[0], sizeof(g_texBase[0]), ini);
    g_texCount = 1;
    GetPrivateProfileStringA("SkillShot", "Spells", kDefaultSpells, buf, sizeof(buf), ini);
    ParseSpells(buf);
    GetPrivateProfileStringA("SkillShot", "ZPad", "5", buf, sizeof(buf), ini);
    g_zPad = (float)atof(buf);
    if (!(g_zPad >= 0.5f && g_zPad <= 50.0f)) g_zPad = 5.0f;
}

// ------------------------------------------------------------------- install
void SkillShot_Install()
{
    // The Wall of Faith preview replaces the decal even with skillshot arrows disabled.
    if (!Sig(kDecal, kDecalSig, sizeof(kDecalSig), "terrain decal") || !CallTargets(kSiteDecal, kDecal))
        return;
    PatchCall(kSiteDecal, (void*)&DecalHook);

    if (!g_enabled || g_spellCount == 0)
        return;
    if (!Sig(kTexCreateCtxAt, kTexCreateCtx, sizeof(kTexCreateCtx), "texture-create loop") ||
        !Sig(kTexCloseCtxAt,  kTexCloseCtx,  sizeof(kTexCloseCtx),  "texture-close loop") ||
        !Sig(kMatBuild,  kMatBuildSig,  sizeof(kMatBuildSig),  "decal matrices") ||
        !Sig(kGetGxTex,  kGetGxTexSig,  sizeof(kGetGxTexSig),  "TextureGetGxTex") ||
        !Sig(kRsSet,     kRsSetSig,     sizeof(kRsSetSig),     "CGxDevice::RsSet") ||
        !Sig(kObjectPtr, kObjectPtrSig, sizeof(kObjectPtrSig), "ObjectPtr") ||
        !Sig(kRangeById, kRangeByIdSig, sizeof(kRangeByIdSig), "spell range by id") ||
        !Sig(kPendingRadius, kPendingRadiusSig, sizeof(kPendingRadiusSig), "pending spell radius") ||
        !Sig(kSFileOpen, kSFileOpenSig, sizeof(kSFileOpenSig), "SFile::OpenFileEx") ||
        !Sig(kSFileClose, kSFileCloseSig, sizeof(kSFileCloseSig), "SFile::Close"))
        return;
    if (!CallTargets(kSiteTexCreate, kTexCreate) ||
        !CallTargets(kSiteTexClose,  kTexClose)) {
        Log("disabled: a call site is not the stock call (another patch?)");
        return;
    }
    PatchCall(kSiteTexCreate, (void*)&TexCreateHook);
    PatchCall(kSiteTexClose,  (void*)&TexCloseHook);
    g_installed = true;
    if (Sig(kStorePoint, kStorePointSig, sizeof(kStorePointSig), "store pick point") &&
        CallTargets(kSiteStorePoint, kStorePoint))
        PatchCall(kSiteStorePoint, (void*)&StorePointHook);
    else
        Log("beyond-range clamp off: the pick's store call is not stock");
    Log("installed: %d spell(s), first %d at %.0f yd, zpad %.1f, %d texture(s), first %s, debug=%d",
        g_spellCount, g_spellId[0], g_spellLen[0], g_zPad, g_texCount, g_texBase[0], g_debug);
}
