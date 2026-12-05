// doublejump.cpp - Survival hunter alternate capstone: one extra jump in the air.
//
// HOW THE STOCK JUMP WORKS (Wow.exe 3.3.5a 12340, docs/DOUBLE_JUMP_RE.md)
//   Lua JumpOrAscendStart 0x5FBF80 -> CGPlayer 0x72EB80 -> queues movement event
//   0xA (0x6ECC20). The local player's event pump handles it at 0x6EFCCB:
//       push 1 / mov ecx,esi / call CMovement::Jump 0x9883F0 / test eax,eax
//   and only on success sends MSG_MOVE_JUMP (opcode 0xBB).
//   CMovement::Jump refuses while flags (+0x44) & 0x2001800 (FLYING|FALLING|ROOT),
//   otherwise calls StartFalling 0x988370(jump speed [0xAA33DC], swim [0xAA33E0]).
//   StartFalling -> 0x9881D0(0) -> 0x987EF0(0) recomputes the horizontal launch
//   (direction from the movement keys + facing, speed from GetCurrentSpeed into
//   +0x8C) ONLY when FALLING is not already set; then it sets FALLING, zeroes
//   the fall timer (+0x80), stores the start z (+0x84) and the launch speed (+0xB8).
//
// THE DOUBLE JUMP
//   We re-point the call at 0x6EFCCF to LocalJump. When the stock jump refuses
//   only because the player is already falling, and the second jump is
//   available, FALLING is cleared for the duration of one more stock Jump(1):
//   the game then performs a completely ordinary jump from the current point in
//   the air - new direction from the keys held NOW, at the CURRENT move speed
//   (the owner's "switch momentum by movement speed"), normal jump height, the
//   normal JumpStart animation - and the pump sends MSG_MOVE_JUMP as usual.
//   No new physics, no server round trip.
//
//   Remote players: stock handles the launch vector and clock when it applies
//   MSG_MOVE_JUMP immediately. Its future-dated event saves the position and
//   fall time but drops the launch vector and speeds. Keep those fields in the
//   jump event's unused payload and restore them when it is applied.
//
// THE TERRAIN GUARD
//   During the airborne phase after a double jump, every movement step goes
//   through DoubleJump_ClipStep (called from PlayerCollide's clip detour at
//   0x762E00, before the client's own world clip). We cast the client's own
//   ground ray (CWorld::Intersect, mask 0x100111, like 0x714B60) under the
//   target column; if the ground there is not legit for this map
//   (djsurface.h, data in <dll dir>\doublejump\<map>.djs) while the column we
//   are in is, the horizontal step is refused. Over a roof or a wall top that
//   feels like brushing an invisible rail at its edge: the player keeps
//   falling straight down beside it and the normal wall collision takes over
//   once below the top. Ordinary airspace over legit ground is untouched.
//
// The server enforces the same rule independently (see DoubleJump.cpp).

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>
#include "doublejump.h"
#include "jumpflip.h"
#include "djsurface.h"

// ---------------------------------------------------------------- addresses
static const DWORD kJump        = 0x009883F0;   // CMovement::Jump, thiscall(int) ret 4
static const BYTE  kJumpSig[]   = { 0x55, 0x8B, 0xEC, 0x83, 0x7D, 0x08, 0x00, 0x53, 0x56, 0x57, 0x8B, 0xF1 };
static const DWORD kLocalCall   = 0x006EFCCF;   // local pump, event 0xA: call Jump
static const DWORD kRemoteApplyCall = 0x006F0DE8; // MSG_MOVE_JUMP: apply the packet or queue it
static const DWORD kRemoteApply = 0x006ED990;
static const BYTE kRemoteApplySig[] = { 0x55, 0x8B, 0xEC, 0x53, 0x8B, 0x5D, 0x08 };
static const DWORD kQueueCopyCall = 0x006EC8FC;  // event constructor: copy MovementInfo
static const DWORD kQueueCopy = 0x006E9050;     // ecx = event, eax = MovementInfo
static const BYTE kQueueCopySig[] = { 0x8B, 0x50, 0x08, 0x89, 0x51, 0x28 };
static const DWORD kQueuedApplyCall = 0x006ED718;  // movement event pump: apply saved MovementInfo
static const DWORD kQueuedApply = 0x006EA9B0;
static const BYTE kQueuedApplySig[] = { 0x55, 0x8B, 0xEC, 0x56, 0x57, 0x8B, 0x7D, 0x08 };
static const DWORD kApplyFall = 0x00988990;     // apply packet fall clock and launch vector
static const BYTE kApplyFallSig[] = { 0x55, 0x8B, 0xEC, 0x8B, 0x55, 0x08, 0x8B, 0x42, 0x3C };
static const DWORD kIntersect   = 0x0077F310;   // CWorld::Intersect thunk (cdecl)
static const DWORD kMapId       = 0x00ADFBC4;   // current map id (cmp with 0x212 = Outland)
static const DWORD kGetSpeed    = 0x00987570;   // CMovement GetCurrentSpeed, thiscall(int) -> st0

static const DWORD kGetActiveGuid = 0x004D3790;
static const BYTE  kGetActiveSig[] = { 0x64, 0x8B, 0x0D, 0x2C, 0x00, 0x00, 0x00, 0xA1 };
static const DWORD kObjectPtr = 0x004D4DB0;
static const BYTE  kObjectPtrSig[] = { 0x55, 0x8B, 0xEC, 0x64, 0x8B, 0x0D, 0x2C };
static const DWORD kGetAuraCount = 0x004F8850;
static const BYTE  kAuraCountSig[] = { 0x8B, 0x81, 0xD0, 0x0D, 0x00, 0x00, 0x83, 0xF8, 0xFF };
static const DWORD kGetAuraInfo = 0x004F8870;
static const BYTE  kAuraInfoSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xB9, 0xD0, 0x0D, 0x00, 0x00, 0xFF };

typedef int   (__thiscall* Jump_t)(void* movement, int arg);
typedef int   (__thiscall* ApplyRemoteMove_t)(void* movement, DWORD time, const void* packet, DWORD type, float extra);
typedef int   (__thiscall* ApplyQueuedMove_t)(void* movement, const void* event);
typedef void  (__thiscall* ApplyFall_t)(void* movement, const void* packet);
typedef char  (__cdecl* Intersect_t)(const float* start, const float* end, float* hit,
                                     float* frac, DWORD flags, DWORD zero);
typedef float (__thiscall* GetSpeed_t)(void* movement, int arg);
typedef unsigned __int64 (__cdecl* GetActiveGuid_t)();
typedef void* (__cdecl* ObjectPtr_t)(DWORD lo, DWORD hi, DWORD typeMask, const char* file, int line);
typedef int   (__thiscall* GetAuraCount_t)(void* unit);
typedef int   (__thiscall* GetAuraInfo_t)(void* unit, int index);

static Jump_t          pJump;
static Intersect_t     pIntersect;
static GetSpeed_t      pGetSpeed;
static GetActiveGuid_t pGetActiveGuid;
static ObjectPtr_t     pObjectPtr;
static GetAuraCount_t  pGetAuraCount;
static GetAuraInfo_t   pGetAuraInfo;

// Unit / CMovement layout (MOVEMENT_PACKET_APPLY_RE.md, PLAYER_COLLISION_DESIGN.md)
static const DWORD kOff_Movement  = 0x788;      // embedded CMovement
static const DWORD kOff_GuidLow   = 0x30;
static const DWORD kOff_GuidHigh  = 0x34;
static const DWORD kOff_Desc      = 0x08;
static const DWORD kDesc_MountDisplay = 0x114;  // UNIT_FIELD_MOUNTDISPLAYID
static const DWORD kMv_Pos        = 0x10;       // x, y, z
static const DWORD kMv_Flags      = 0x44;
static const DWORD kMv_HSpeed     = 0x8C;       // horizontal speed frozen at launch
static const DWORD kMv_Launch     = 0xB8;       // launch vertical speed, negative = up
static const DWORD kTypeMaskUnitOrPlayer = 0x18;

static const DWORD kMoveOnTransport = 0x00000200;
static const DWORD kMoveNoGravity   = 0x00000400;
static const DWORD kMoveRoot        = 0x00000800;
static const DWORD kMoveFalling     = 0x00001000;
static const DWORD kMoveSwimming    = 0x00200000;
static const DWORD kMoveFlying      = 0x02000000;
static const DWORD kMoveBlockers    = kMoveOnTransport | kMoveNoGravity | kMoveRoot |
                                      kMoveSwimming | kMoveFlying;

// ---------------------------------------------------------------- settings
static int  g_on = 1;
static int  g_aura = 81541;       // marker aura linked to the talent (visible to clients)
static int  g_remote = 1;         // use the sender's launch data for observed double jumps
static int  g_guardOn = 1;
static int  g_debug = 0;
static char g_dir[MAX_PATH];
static char g_log[MAX_PATH];

static int  g_installed = 0;
static bool g_used = false;       // the extra jump is spent for this airborne phase
static bool g_guard = false;      // terrain guard armed (after a double jump, until landing)

// Units that just air-jumped: their JumpStart animation is the Acrobatics flip.
struct FlipNote { void* unit; DWORD tick; };
static FlipNote g_flip[8];
static int g_flipNext = 0;
static void NoteFlip(void* unit)
{
    g_flip[g_flipNext].unit = unit;
    g_flip[g_flipNext].tick = GetTickCount();
    g_flipNext = (g_flipNext + 1) % 8;
}

bool DoubleJump_TakeFlip(void* unit)
{
    DWORD now = GetTickCount();
    for (int i = 0; i < 8; ++i)
        if (g_flip[i].unit == unit && unit && now - g_flip[i].tick < 500) {
            g_flip[i].unit = 0;
            return true;
        }
    return false;
}

static DoubleJump::Surface g_surface;
static DWORD g_surfaceMap = 0xFFFFFFFF;   // map g_surface was (tried to be) loaded for

static void Log(const char* fmt, ...)
{
    if (!g_log[0])
        return;
    char line[512];
    SYSTEMTIME t;
    GetLocalTime(&t);
    int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "[%02d:%02d:%02d.%03d] doublejump: ",
                        t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    int m = _vsnprintf_s(line + n, sizeof(line) - n - 2, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (m < 0)
        m = (int)strlen(line + n);
    n += m;
    line[n++] = '\r';
    line[n++] = '\n';
    HANDLE h = CreateFileA(g_log, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return;
    DWORD w = 0;
    WriteFile(h, line, (DWORD)n, &w, NULL);
    CloseHandle(h);
}

static bool Readable(const void* p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT)
        return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))
        return false;
    return (const BYTE*)p + n <= (const BYTE*)mbi.BaseAddress + mbi.RegionSize;
}

static bool Sig(DWORD at, const BYTE* sig, size_t n, const char* what)
{
    if (Readable((const void*)at, n) && memcmp((const void*)at, sig, n) == 0)
        return true;
    Log("disabled: signature mismatch for %s at 0x%08X", what, at);
    return false;
}

// ---------------------------------------------------------------- helpers
static DWORD& Flags(void* mv) { return *(DWORD*)((BYTE*)mv + kMv_Flags); }

static void* LocalUnit()
{
    unsigned __int64 g = pGetActiveGuid();
    if (!g)
        return NULL;
    return pObjectPtr((DWORD)g, (DWORD)(g >> 32), kTypeMaskUnitOrPlayer, "doublejump.cpp", 0);
}

static bool HasAura(void* unit, int spellId)
{
    int n = pGetAuraCount(unit);
    if (n < 0 || n > 256)
        n = 64;
    for (int i = 0; i < n; ++i)
        if (pGetAuraInfo(unit, i) == spellId)
            return true;
    return false;
}

static bool Mounted(void* unit)
{
    const BYTE* desc = *(const BYTE* const*)((const BYTE*)unit + kOff_Desc);
    return desc && *(const DWORD*)(desc + kDesc_MountDisplay) != 0;
}

// Reads a surface file on demand (a tiled DJS2 file stays open while we are on its map).
class FileReader : public DoubleJump::Reader {
public:
    explicit FileReader(HANDLE h) : m_h(h) {}
    ~FileReader() { CloseHandle(m_h); }
    bool Read(uint32_t offset, void* dst, uint32_t size)
    {
        OVERLAPPED ov;
        memset(&ov, 0, sizeof(ov));
        ov.Offset = offset;
        DWORD got = 0;
        return ReadFile(m_h, dst, size, &got, &ov) && got == size;
    }
private:
    HANDLE m_h;
};

// Tiles a DJS2 surface keeps inflated: the 3x3 around the player plus slack.
static const uint32_t kClientMaxTiles = 12;

// The legit-surface data for the map we are on, or NULL (no data = no double jump).
static DoubleJump::Surface* SurfaceHere()
{
    DWORD map = *(const DWORD*)kMapId;
    if (map != g_surfaceMap) {
        g_surfaceMap = map;
        g_surface.Clear();
        char path[MAX_PATH];
        _snprintf_s(path, sizeof(path), _TRUNCATE, "%sdoublejump\\%03u.djs", g_dir, map);
        HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD size = GetFileSize(h, NULL);
            if (size == INVALID_FILE_SIZE)
                size = 0;
            g_surface.Open(new FileReader(h), size, kClientMaxTiles);   // owns h from here
        }
        Log("map %u: surface data %s (%s, version %u)", map,
            g_surface.Loaded() ? "loaded" : "absent", g_surface.Tiled() ? "tiled" : "flat",
            g_surface.DataVersion());
    }
    return g_surface.Loaded() ? &g_surface : NULL;
}

// Keep the tiles around the local player inflated (tiled data only; cheap when
// the player has not left the centre tile).
static void FocusSurface(void* mv)
{
    DoubleJump::Surface* s = SurfaceHere();
    if (s && s->Tiled()) {
        const float* p = (const float*)((BYTE*)mv + kMv_Pos);
        s->Focus(p[0], p[1]);
    }
}

// Ground right under (x, y) starting just above z: legit or not. No ground = not.
// The ground the player would stand on at (x, y): the HIGHEST hit under the
// whole footprint, not just under the centre. A thin fence or rail carries the
// body while the centre column still sees the ground beside it, and the server
// judges the landing by the player's real height - so the client must too.
static const float kFoot = 0.4f;   // ~ player collision radius
static bool GroundUnder(float x, float y, float z, float* gz)
{
    static const float off[5][2] = { { 0, 0 }, { kFoot, 0 }, { -kFoot, 0 }, { 0, kFoot }, { 0, -kFoot } };
    bool any = false;
    for (int i = 0; i < 5; ++i) {
        float start[3] = { x + off[i][0], y + off[i][1], z + 0.25f };
        float end[3]   = { start[0], start[1], z - 250.0f };
        float hit[3]   = { start[0], start[1], end[2] };
        float frac = 1.0f;
        if (!pIntersect(start, end, hit, &frac, 0x100111, 0))
            continue;
        if (!any || hit[2] > *gz)
            *gz = hit[2];                            // stock (0x714B60) reads the hit point
        any = true;
    }
    return any;
}

static bool ColumnLegit(DoubleJump::Surface* s, float x, float y, float z)
{
    float gz;
    if (!GroundUnder(x, y, z, &gz))
        return false;
    return s->IsLegitGround(x, y, gz);
}

// May this player take the air jump now? (`mv` is falling and Jump refused.)
static bool MayAirJump(void* unit, void* mv)
{
    DWORD f = Flags(mv);
    if (!(f & kMoveFalling) || (f & kMoveBlockers))
        return false;
    if (g_used || Mounted(unit) || !HasAura(unit, g_aura))
        return false;
    if (!SurfaceHere())
        return false;
    FocusSurface(mv);                                // tiled data: usually already done at the ground jump
    // Not while flung: a knockback launches harder or faster than a jump/run.
    // (The server tracks knockbacks exactly; this only avoids a predicted jump
    // it would refuse.)
    float launch = *(float*)((BYTE*)mv + kMv_Launch);           // <0 = up
    float hspeed = *(float*)((BYTE*)mv + kMv_HSpeed);
    float speed = pGetSpeed(mv, 0);
    if (launch < -(DoubleJump::kJumpSpeed + 0.5f) || hspeed > speed * 1.25f + 0.5f)
        return false;
    return true;
}

// ---------------------------------------------------------------- hooks
static int __fastcall LocalJump(void* mv, void* /*edx*/, int arg)
{
    int r = pJump(mv, arg);
    __try {
        if (r) {
            g_used = false;                          // a jump from the ground: fresh phase
            g_guard = false;
            // Inflate the tiles around us now, not at the air jump.
            void* me = LocalUnit();
            if (me && (BYTE*)me + kOff_Movement == mv && HasAura(me, g_aura))
                FocusSurface(mv);
            return r;
        }
        void* me = LocalUnit();
        if (!me || (BYTE*)me + kOff_Movement != mv || !MayAirJump(me, mv))
            return r;
        DWORD& f = Flags(mv);
        DWORD const saved = f;
        // Keys pressed or released in the air do not change the move flags: the
        // start/stop handlers (e.g. StartStrafe 0x988B00) only record PENDING_*
        // bits that landing applies. Apply them now, as landing would, so the
        // relaunch takes the keys held NOW (and MSG_MOVE_JUMP carries them).
        if (f & 0x4000)  f &= ~0x3u;                 // PENDING_STOP: forward/back released
        if (f & 0x8000)  f &= ~0xCu;                 // PENDING_STRAFE_STOP
        if (f & 0x10000) f = (f & ~0x2u) | 0x1u;     // PENDING_FORWARD
        if (f & 0x20000) f = (f & ~0x1u) | 0x2u;     // PENDING_BACKWARD
        if (f & 0x40000) f = (f & ~0x8u) | 0x4u;     // PENDING_STRAFE_LEFT
        if (f & 0x80000) f = (f & ~0x4u) | 0x8u;     // PENDING_STRAFE_RIGHT
        f &= ~0xFC000u;
        f &= ~kMoveFalling;                          // let the stock jump run once more
        r = pJump(mv, arg);
        if (!r) {
            f = saved;
            return r;
        }
        g_used = true;
        g_guard = g_guardOn != 0;
        NoteFlip(me);
        JumpFlip_PlayFlip(me);
        if (g_debug) {
            const float* p = (const float*)((BYTE*)mv + kMv_Pos);
            Log("air jump at (%.2f, %.2f, %.2f) hspeed %.2f", p[0], p[1], p[2],
                *(float*)((BYTE*)mv + kMv_HSpeed));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return r;
}

static void* RemoteJumpUnit(void* mv)
{
    __try {
        DWORD const f = Flags(mv);
        if (!(f & kMoveFalling) || (f & kMoveBlockers))
            return nullptr;
        void* unit = (BYTE*)mv - kOff_Movement;
        DWORD lo = *(DWORD*)((BYTE*)unit + kOff_GuidLow);
        DWORD hi = *(DWORD*)((BYTE*)unit + kOff_GuidHigh);
        if ((hi & 0xF0000000u) != 0 || pObjectPtr(lo, hi, kTypeMaskUnitOrPlayer,
                                                  "doublejump.cpp", 0) != unit)
            return nullptr;
        if (HasAura(unit, g_aura))
            return unit;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return nullptr;
}

static int __fastcall ApplyRemoteJump(void* mv, void* /*edx*/, DWORD time, const void* packet, DWORD type, float extra)
{
    bool const airborne = (Flags(mv) & kMoveFalling) != 0;
    int const applied = ((ApplyRemoteMove_t)kRemoteApply)(mv, time, packet, type, extra);
    if (applied && g_remote && airborne)
        if (void* unit = RemoteJumpUnit(mv))
        {
            NoteFlip(unit);
            JumpFlip_PlayFlip(unit);
            if (g_debug)
                Log("observer air jump applied immediately");
        }
    return applied;
}

// Jump events have no special parameters at +0x3C..+0x48. The original copy
// still saves position and fall time, after we add the four launch fields.
__declspec(naked) static void CopyQueuedJump()
{
    __asm {
        cmp  dword ptr [ecx + 0x0C], 0x0A
        jne  stock
        mov  dword ptr [ecx + 0x3C], 0
        test dword ptr [eax + 0x10], 0x1000
        jz   stock
        mov  edx, [eax + 0x40]
        mov  [ecx + 0x3C], edx
        mov  edx, [eax + 0x44]
        mov  [ecx + 0x40], edx
        mov  edx, [eax + 0x48]
        mov  [ecx + 0x44], edx
        mov  edx, [eax + 0x4C]
        mov  [ecx + 0x48], edx
    stock:
        mov  edx, 0x006E9050
        jmp  edx
    }
}

struct FallData
{
    BYTE unused[0x3C];
    DWORD time;
    float launch;
    float direction[2];
    float speed;
};

static_assert(offsetof(FallData, time) == 0x3C && offsetof(FallData, speed) == 0x4C,
              "FallData must match the native movement packet");

static bool ReadQueuedFall(const BYTE* event, FallData& fall)
{
    memcpy(&fall.time, event + 0x38, sizeof(fall) - offsetof(FallData, time));
    return fabsf(fall.launch + DoubleJump::kJumpSpeed) < 0.1f &&
        fabsf(fall.direction[0]) <= 1.01f && fabsf(fall.direction[1]) <= 1.01f &&
        fall.speed >= 0.0f && fall.speed <= 100.0f;
}

static int __fastcall ApplyQueuedMove(void* mv, void* /*edx*/, const void* event)
{
    bool const airborne = (Flags(mv) & kMoveFalling) != 0;
    int const applied = ((ApplyQueuedMove_t)kQueuedApply)(mv, event);
    const BYTE* queued = (const BYTE*)event;
    if (!applied || !g_remote || *(const DWORD*)(queued + 0x0C) != 0x0A)
        return applied;
    void* unit = RemoteJumpUnit(mv);
    FallData fall{};
    if (!unit || !ReadQueuedFall(queued, fall))
        return applied;

    ((ApplyFall_t)kApplyFall)(mv, &fall);
    if (airborne)
    {
        NoteFlip(unit);
        JumpFlip_PlayFlip(unit);
        if (g_debug)
            Log("observer air jump from queue: fall %u ms, hspeed %.2f", fall.time, fall.speed);
    }
    return applied;
}

bool DoubleJump_ClipStep(void* mv, float* dx, float* dy)
{
    if (!g_installed || !g_guard)
        return false;
    __try {
        void* me = LocalUnit();
        if (!me || (BYTE*)me + kOff_Movement != mv)
            return false;
        if (!(Flags(mv) & kMoveFalling)) {
            g_guard = false;                         // landed: the phase is over
            g_used = false;
            return false;
        }
        if (*dx == 0.0f && *dy == 0.0f)
            return false;
        DoubleJump::Surface* s = SurfaceHere();
        if (!s)
            return false;
        const float* p = (const float*)((BYTE*)mv + kMv_Pos);
        if (ColumnLegit(s, p[0] + *dx, p[1] + *dy, p[2]))
            return false;
        if (!ColumnLegit(s, p[0], p[1], p[2]))
            return false;                            // already over it: never trap anyone
        if (g_debug) {
            static DWORD s_last = 0;
            DWORD now = GetTickCount();
            if (now - s_last >= 250) {
                s_last = now;
                Log("guard: refused step (%.3f, %.3f) at (%.2f, %.2f, %.2f)",
                    *dx, *dy, p[0], p[1], p[2]);
            }
        }
        *dx = 0.0f;
        *dy = 0.0f;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ---------------------------------------------------------------- setup
void DoubleJump_LoadSettings(const char* dir)
{
    strncpy_s(g_dir, sizeof(g_dir), dir, _TRUNCATE);
    _snprintf_s(g_log, sizeof(g_log), _TRUNCATE, "%sAnimSpeedFix.log", dir);
    char ini[MAX_PATH];
    _snprintf_s(ini, sizeof(ini), _TRUNCATE, "%sAnimSpeedFix.ini", dir);
    if (GetFileAttributesA(ini) == INVALID_FILE_ATTRIBUTES)
        return;                                      // shipped case: compiled defaults
    g_on = GetPrivateProfileIntA("DoubleJump", "Enabled", g_on, ini);
    g_aura = GetPrivateProfileIntA("DoubleJump", "Aura", g_aura, ini);
    g_remote = GetPrivateProfileIntA("DoubleJump", "Remote", g_remote, ini);
    g_guardOn = GetPrivateProfileIntA("DoubleJump", "Guard", g_guardOn, ini);
    g_debug = GetPrivateProfileIntA("DoubleJump", "Debug", g_debug, ini);
}

// Re-point a `call rel32` that must currently target `expect`.
static bool PatchCall(DWORD site, DWORD expect, void* to, const char* what)
{
    if (!Readable((void*)site, 5) || *(BYTE*)site != 0xE8 ||
        site + 5 + *(LONG*)(site + 1) != expect) {
        Log("disabled: %s at 0x%08X is not `call 0x%08X`", what, site, expect);
        return false;
    }
    DWORD old = 0;
    if (!VirtualProtect((void*)site, 5, PAGE_EXECUTE_READWRITE, &old))
        return false;
    *(LONG*)(site + 1) = (LONG)((DWORD)to - (site + 5));
    VirtualProtect((void*)site, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, 5);
    return true;
}

void DoubleJump_Install()
{
    if (!g_on)
        return;
    if (!Sig(kJump, kJumpSig, sizeof(kJumpSig), "CMovement::Jump") ||
        !Sig(kGetActiveGuid, kGetActiveSig, sizeof(kGetActiveSig), "GetActiveGuid") ||
        !Sig(kObjectPtr, kObjectPtrSig, sizeof(kObjectPtrSig), "ObjectPtr") ||
        !Sig(kGetAuraCount, kAuraCountSig, sizeof(kAuraCountSig), "GetAuraCount") ||
        !Sig(kGetAuraInfo, kAuraInfoSig, sizeof(kAuraInfoSig), "GetAuraInfo"))
        return;
    pJump = (Jump_t)kJump;
    pIntersect = (Intersect_t)kIntersect;
    pGetSpeed = (GetSpeed_t)kGetSpeed;
    pGetActiveGuid = (GetActiveGuid_t)kGetActiveGuid;
    pObjectPtr = (ObjectPtr_t)kObjectPtr;
    pGetAuraCount = (GetAuraCount_t)kGetAuraCount;
    pGetAuraInfo = (GetAuraInfo_t)kGetAuraInfo;
    if (!PatchCall(kLocalCall, kJump, (void*)LocalJump, "local jump call"))
        return;
    if (g_remote && Sig(kRemoteApply, kRemoteApplySig, sizeof(kRemoteApplySig), "remote jump application"))
        PatchCall(kRemoteApplyCall, kRemoteApply, (void*)ApplyRemoteJump, "remote jump application call");
    if (g_remote && Sig(kApplyFall, kApplyFallSig, sizeof(kApplyFallSig), "movement fall data") &&
        Sig(kQueuedApply, kQueuedApplySig, sizeof(kQueuedApplySig), "queued movement application") &&
        Sig(kQueueCopy, kQueueCopySig, sizeof(kQueueCopySig), "queued movement copy") &&
        PatchCall(kQueueCopyCall, kQueueCopy, (void*)CopyQueuedJump, "queued movement copy call"))
        PatchCall(kQueuedApplyCall, kQueuedApply, (void*)ApplyQueuedMove, "queued movement application call");
    g_installed = 1;
    Log("on: aura %d, remote %d, guard %d", g_aura, g_remote, g_guardOn);
}
