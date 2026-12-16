// portrait.cpp - WC3-style unit portraits: a model's own portrait model.
//
// THE CLIENT
// ----------
// 0x00619580 cdecl(CSimpleTexture* tex, CGUnit* unit) renders one unit-frame
// portrait (SetPortraitTexture, UNIT_PORTRAIT_UPDATE; PortraitButton.cpp):
//
//   0x006196BB  scene = 0x0081C080()                 new private CM2Scene
//   0x006196CD  eax = [unit+0xB4]                    the unit's world CM2Model
//   0x006196D3  push 0 / push eax / mov ecx,edi
//   0x006196D8  call 0x0081F970                      model = scene->CloneModel(src, 0)
//   0x006196F1  0x008278E0(model, 0)                 has camera 0? (loads the model
//                                                    synchronously first)
//   0x00619709  0x00827960(model, 0)                 -> that camera; else a default
//                                                    framing from the bounds (0x4BFCA0)
//   ... renders the model into a 64x64 target, caches it per GUID (0xC5CE08).
//
// The two CM2Scene factories, both __thiscall(scene, a, flags), ret 8:
//   0x0081F8F0  CreateModel(path, flags)   - the asset by file name (0x0081C390
//               normalises it, .mdx/.mdl -> .m2, looks it up or loads it)
//   0x0081F970  CloneModel(CM2Model*, flags) - same asset ([src+0x2C]) and state
// A model's shared asset [model+0x2C] keeps its normalised file path at +0x3C
// (char[0x104]; +0x140 points at the file name inside it) - written at 0x0081C637.
//
// THE CHANGE
// ----------
// That call, and the model frames' SetUnit clone at 0x005975CA (so an addon's live
// 3D portrait - a PlayerModel with SetUnit + SetCamera(0) - shows the same model,
// animated), land in CloneOrPortrait instead. If the unit's model is
// <dir>\<name>.m2 and <dir>\<name>_portrait.m2 is in the client's archives, the
// portrait scene gets CreateModel(<name>_portrait.m2) - a WC3 portrait model with
// its own camera 0 - else the stock clone. The answer per model path is cached
// (a missing file must not hit the archives on every portrait refresh, and a
// missing model would come back as the engine's error cube, 0xA34B60).

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "portrait.h"

// ------------------------------------------------------------------ client ABI
static const DWORD kCallInsn       = 0x006196D8;   // the E8 itself
static const DWORD kCallSite       = 0x006196CD;
static const BYTE  kCallSig[]      = { 0x8B, 0x83, 0xB4, 0x00, 0x00, 0x00,   // mov eax,[ebx+0xB4]
                                       0x6A, 0x00, 0x50, 0x8B, 0xCF,         // push 0 / push eax / mov ecx,edi
                                       0xE8, 0x93, 0x62, 0x20, 0x00 };       // call 0x0081F970
// Model frames (PlayerModel:SetUnit, the live 3D portraits of unit-frame addons):
// 0x005975B0 __thiscall(CSimpleModel* this, CGUnit* unit), ret 4 - a virtual (vtable
// slots .rdata 0x00A145AC / 0x00A14A6C) cloning [unit+0xB4] into the frame's own scene
// (0x0095F650: [this+0x29C], created on first use by 0x0081C080).
static const DWORD kFrameCallInsn  = 0x005975CA;
static const DWORD kFrameCallSite  = 0x005975BA;
static const BYTE  kFrameCallSig[] = { 0x8B, 0x80, 0xB4, 0x00, 0x00, 0x00,   // mov eax,[eax+0xB4]
                                       0x6A, 0x00, 0x50,                     // push 0 / push eax
                                       0xE8, 0x88, 0x80, 0x3C, 0x00,         // call 0x0095F650
                                       0x8B, 0xC8,                           // mov ecx,eax
                                       0xE8, 0xA1, 0x83, 0x28, 0x00 };       // call 0x0081F970
static const DWORD kCreateModel    = 0x0081F8F0;
static const BYTE  kCreateSig[]    = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x85, 0xC0, 0x53, 0x8B, 0xD9 };
static const DWORD kCloneModel     = 0x0081F970;
static const BYTE  kCloneSig[]     = { 0x55, 0x8B, 0xEC, 0x53, 0x57, 0x8B, 0x7D, 0x08, 0x85, 0xFF, 0x8B, 0xD9 };
static const DWORD kSFileOpen      = 0x00424B50;   // stdcall(archive=0, name, flags, HANDLE* out) -> ok
static const BYTE  kSFileOpenSig[] = { 0x55, 0x8B, 0xEC, 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF };
static const DWORD kSFileClose     = 0x00422910;   // stdcall(HANDLE)
static const BYTE  kSFileCloseSig[] = { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x75, 0x08, 0x85, 0xF6 };
static const DWORD kModel_Asset    = 0x2C;
static const DWORD kAsset_Path     = 0x3C;
static const int   kAssetPathLen   = 0x104;

typedef void* (__thiscall* CreateModel_t)(void* scene, const char* path, DWORD flags);
typedef void* (__thiscall* CloneModel_t)(void* scene, void* src, DWORD flags);
typedef int   (__stdcall*  SFileOpen_t)(void* archive, const char* name, DWORD flags, void** out);
typedef int   (__stdcall*  SFileClose_t)(void* h);

// --------------------------------------------------------------- settings
static char g_dir[MAX_PATH];
static int  g_enabled = 1;
static int  g_debug = 0;
static int  g_installed = 0;

// model path -> its portrait model's path, or "" when it has none
static const int kCacheSize = 128;
static char g_cacheKey[kCacheSize][kAssetPathLen];
static char g_cacheAlt[kCacheSize][kAssetPathLen];
static int  g_cacheCount = 0;
static int  g_cacheNext = 0;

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
                          "[portrait pid%lu] %s\r\n", GetCurrentProcessId(), msg);
    if (len < 0) return;

    HANDLE h = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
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

static bool VerifySig(DWORD addr, const BYTE* sig, size_t n, const char* name)
{
    if (!Readable((void*)addr, n)) {
        Log("0x%08X (%s) not readable - disabled", addr, name);
        return false;
    }
    if (memcmp((void*)addr, sig, n) != 0) {
        Log("0x%08X (%s) signature mismatch - disabled (wrong Wow.exe build?)", addr, name);
        return false;
    }
    return true;
}

void Portrait_LoadSettings(const char* dir)
{
    if (dir)
        strncpy_s(g_dir, sizeof(g_dir), dir, _TRUNCATE);
    char ini[MAX_PATH];
    _snprintf_s(ini, sizeof(ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);
    g_enabled = GetPrivateProfileIntA("Portrait", "Enabled", 1, ini);
    g_debug   = GetPrivateProfileIntA("Portrait", "Debug", 0, ini);
}

// ------------------------------------------------------------------ lookup
static bool InArchives(const char* rel)
{
    void* h = NULL;
    if (!((SFileOpen_t)kSFileOpen)(NULL, rel, 0, &h) || !h)
        return false;
    ((SFileClose_t)kSFileClose)(h);
    return true;
}

// <dir>\<name>.m2 -> <dir>\<name>_portrait.m2 if that file exists, else "".
static const char* PortraitFor(const char* path)
{
    for (int i = 0; i < g_cacheCount; ++i)
        if (_stricmp(g_cacheKey[i], path) == 0)
            return g_cacheAlt[i];

    char alt[kAssetPathLen];
    alt[0] = 0;
    size_t const n = strlen(path);
    if (n > 3 && n + 9 < sizeof(alt) && _stricmp(path + n - 3, ".m2") == 0) {
        size_t const stem = n - 3;
        bool const already = stem >= 9 && _strnicmp(path + stem - 9, "_portrait", 9) == 0;
        if (!already) {
            memcpy(alt, path, stem);
            memcpy(alt + stem, "_portrait.m2", 13);
            if (!InArchives(alt))
                alt[0] = 0;
        }
    }

    int const slot = g_cacheCount < kCacheSize ? g_cacheCount++ : (g_cacheNext++ % kCacheSize);
    strncpy_s(g_cacheKey[slot], kAssetPathLen, path, _TRUNCATE);
    strncpy_s(g_cacheAlt[slot], kAssetPathLen, alt, _TRUNCATE);
    if (alt[0] && g_debug)
        Log("%s -> %s", path, alt);
    return g_cacheAlt[slot];
}

// The portrait renderer's CloneModel call lands here: thiscall in (ecx = scene,
// two stack args, callee pops 8) - __fastcall with an unused edx is the same.
static void* __fastcall CloneOrPortrait(void* scene, void* /*edx*/, void* src, DWORD flags)
{
    if (g_enabled && src) {
        BYTE* const asset = *(BYTE**)((BYTE*)src + kModel_Asset);
        if (asset && Readable(asset + kAsset_Path, kAssetPathLen)) {
            char path[kAssetPathLen];
            memcpy(path, asset + kAsset_Path, kAssetPathLen);
            path[kAssetPathLen - 1] = 0;
            const char* alt = PortraitFor(path);
            if (alt[0]) {
                if (void* model = ((CreateModel_t)kCreateModel)(scene, alt, 0))
                    return model;
                Log("CreateModel(%s) failed - stock portrait", alt);
            }
        }
    }
    return ((CloneModel_t)kCloneModel)(scene, src, flags);
}

// ------------------------------------------------------------------ install
static bool Retarget(DWORD insn)
{
    BYTE* p = (BYTE*)insn;
    DWORD old = 0;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) {
        Log("VirtualProtect failed at 0x%08X - disabled", insn);
        return false;
    }
    *(DWORD*)(p + 1) = (DWORD)&CloneOrPortrait - (insn + 5);
    DWORD ignored = 0;
    VirtualProtect(p, 5, old, &ignored);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return true;
}

void Portrait_Install()
{
    if (!g_enabled || g_installed)
        return;

    if (!VerifySig(kCallSite, kCallSig, sizeof(kCallSig), "portrait CloneModel call") ||
        !VerifySig(kFrameCallSite, kFrameCallSig, sizeof(kFrameCallSig), "model frame CloneModel call") ||
        !VerifySig(kCreateModel, kCreateSig, sizeof(kCreateSig), "CM2Scene::CreateModel") ||
        !VerifySig(kCloneModel, kCloneSig, sizeof(kCloneSig), "CM2Scene::CloneModel") ||
        !VerifySig(kSFileOpen, kSFileOpenSig, sizeof(kSFileOpenSig), "SFile::OpenFileEx") ||
        !VerifySig(kSFileClose, kSFileCloseSig, sizeof(kSFileCloseSig), "SFile::CloseFile")) {
        g_enabled = 0;
        return;
    }

    // Retarget the rel32 of both calls. Five bytes each, no trampoline.
    if (!Retarget(kCallInsn) || !Retarget(kFrameCallInsn)) {
        g_enabled = 0;
        return;
    }

    g_installed = 1;
    Log("installed: portraits and model frames use <model>_portrait.m2 when it exists (debug=%d)", g_debug);
}
