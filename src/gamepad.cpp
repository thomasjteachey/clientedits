// gamepad.cpp - controller support in the client itself, for XInput pads (Xbox
// pads; PlayStation pads through Steam Input or DS4Windows). No addon, no
// version.dll (it rides in client-tweaks' dinput8.dll, so it never fights
// Lumenveil), and it goes through the client's own input code instead of moving
// the mouse pointer:
//
//   left stick   the character turns to the stick's direction (relative to the
//                camera) and runs forward, as in the modern client: stick-down
//                runs toward the camera. FaceMovement=0: the movement keys in
//                eight directions instead (stick-down backpedals like S)
//   right stick  the camera, through the client's dormant joystick-camera path:
//                orbits while standing, and while moving the character follows
//                the camera (as with the left mouse button held)
//   buttons      key bindings by name (RunBinding, run as Blizzard code so
//                protected actions work), with LT / RT as modifier layers
//   cursor mode  a toggle (Back by default): the right stick moves the mouse
//                pointer, A / B are the left / right mouse buttons
//
// REVERSING (Wow.exe 3.3.5a 12340, read statically 2026-12-19)
// ---------------------------------------------------------------------------
// CGInputControl = [0x00C24954]; its control bits are at +4 (forward 0x10, back
// 0x20, strafe left 0x40 / right 0x80, turn 0x100/0x200, autorun 0x1000, left /
// right mouse button 0x1 / 0x2, and the joystick's own pair 0x2000000 /
// 0x4000000, which the bit logic groups with the mouse buttons: masks
// 0x2000001 and 0x4000002 in 0x5FA170).
//
//   0x005FBE10  SetControl, thiscall(ic, bit, start, timeMs, 0), ret 0x10: what
//               the mouse-button handlers use; start -> 0x5FA170 (set bit),
//               stop -> 0x5FA450 (clear bit), then 0x5FBBC0(ic, time, 1), the
//               same tail as the Lua MoveForwardStart (0x5FC200) /
//               MoveForwardStop (0x5FC250) / StrafeLeftStart (0x5FC440, bit
//               0x40) / StrafeRightStart (0x5FC4D0, 0x80). Those Lua functions
//               add only a taint test (0x5191C0) on top.
//   0x005FB260  CGInputControl::SetFacing, thiscall(ic, timeMs, float facing),
//               ret 8: what mouse look turns the player with (0x6023D0 calls
//               it); sets the facing + sends it (0x72EA50), and on the first
//               call locks the camera yaw (0x6019B0, ic+0x44 = 1) so the view
//               stays put while the character turns - released when a keyboard
//               turn bit (0x300) is next set (0x5FA34F). It does nothing
//               unless 0x5FA6B0 agrees: the camera is on the player and
//               bits & 0x2000001 (left button or joystick bit) are held.
//   CGCamera+0x14 the view matrix, row 0 = forward: world yaw = atan2(m1, m0)
//               (docs/SPECTATE_CAMERA_RE.md). Unit facing = unit+0x7A8 (not vtable +0x14C).
//   0x00B499A4  the client's current time in ms (what those functions pass).
//   0x004FA33C  `call 0x5FAB70` with ecx = the input control: the world frame's
//               per-frame input update, thiscall(ic, float dt) ret 4. Hooked as
//               a call site (re-pointed rel32): the original runs, then Tick.
//   0x005FAB70  that update. Its first block is the 3.3.5 joystick camera
//               (dead in practice: gated on [0x00AD192C] != -1, the winmm
//               joystick config): with bit 0x6000000 held it calls
//               CGCamera::MouseMove(cam, axisX * 800 * dt, axisY * 600 * dt, 0)
//               and, when 0x5FA110 says so, 0x6023D0 to turn the player to the
//               camera. Tick does the same with the right stick.
//   0x004F5960  the active camera, cdecl() -> CGCamera* ([[0xB7436C]+0x7E20]).
//   0x006020B0  CGCamera::MouseMove, thiscall(cam, float dx, float dy, float*
//               out), ret 0xC: the mouse-look delta handler (0x5FBA60, the
//               relative mouse-move event, calls it too); applies mouseInvert*,
//               the yaw/pitch speeds and the pitch clamp.
//   0x005FA110  "steer with the camera?", thiscall(ic, player) ret 4: bit
//               0x2000001 held and the player is moving and controllable.
//   0x006023D0  CGCamera: turn the player to the camera's yaw/pitch
//               (0x5FB260 SetFacing / 0x5FBE70 SetPitch, which send the facing
//               packets), thiscall(cam).
//   0x004D3790  active player guid, cdecl() -> edx:eax
//   0x004D4DB0  ObjectPtr, cdecl(lo, hi, typeMask, file, line)
//   0x00819210  FrameScript_Execute, cdecl(code, source, taint): stores taint
//               in [0x00D4139C] for the run; 0 = Blizzard code, so protected
//               bindings (action buttons, targeting, movement) run.
//   RunBinding  Lua 0x0055FAD0: RunBinding("CMD") = key down, RunBinding("CMD",
//               "up") = key up (string at 0x00A0EEF0), straight into the
//               bindings object with the current taint.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>
#include "gamepad.h"

// ------------------------------------------------------------------ client ABI
static const DWORD kSiteFrame     = 0x004FA33C;   // call 0x5FAB70
static const BYTE  kSiteFrameSig[] = { 0x8B, 0xC8, 0xE8, 0x2F, 0x08, 0x10, 0x00 };  // at 0x4FA33A
static const DWORD kSiteFrameSigAt = 0x004FA33A;
static const DWORD kInputUpdate   = 0x005FAB70;

static const DWORD kSetControl    = 0x005FBE10;
static const BYTE  kSetControlSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0x7D, 0x0C, 0x00, 0x53, 0x8B, 0x5D, 0x08 };
static const DWORD kGetCamera     = 0x004F5960;
static const BYTE  kGetCameraSig[] = { 0xA1, 0x6C, 0x43, 0xB7, 0x00, 0x85, 0xC0 };
static const DWORD kMouseMove     = 0x006020B0;
static const BYTE  kMouseMoveSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x14, 0x53, 0x8B, 0x5D, 0x10 };
static const DWORD kSteer         = 0x005FA110;
static const BYTE  kSteerSig[]    = { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x75, 0x08, 0x57, 0x56 };
static const DWORD kFaceCamera    = 0x006023D0;
static const BYTE  kFaceCameraSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0x53, 0x56, 0x57, 0x68, 0x1E, 0x10, 0x00, 0x00 };
static const DWORD kSetFacing     = 0x005FB260;   // thiscall(ic, timeMs, float facing) ret 8
static const BYTE  kSetFacingSig[] = { 0x55, 0x8B, 0xEC, 0x53, 0x8B, 0xD9, 0xE8, 0x45, 0xF4, 0xFF, 0xFF };
static const int   kCamMatrix     = 0x14;         // CGCamera 3x3, row 0 = forward
static const int   kUnitFacing    = 0x7A8;        // CGUnit: movement (+0x788) facing (+0x20), radians
// What SetFacing does underneath, called directly: its gate (0x5FA6B0) only
// lets it act during mouse look, and raising the joystick bit for the call
// did not get the stick through (12-19, owner: still only runs forward).
static const DWORD kUnitSetFacing = 0x0072EA50;   // CGUnit: thiscall(unit, timeMs, float facing) ret 8 - set + send
static const BYTE  kUnitSetFacingSig[] = { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x08, 0x8B, 0x08 };
static const DWORD kCamLockYaw    = 0x006019B0;   // CGCamera: thiscall(cam) - yaw stops following the target's facing
static const BYTE  kCamLockYawSig[] = { 0x55, 0x8B, 0xEC, 0x51, 0x56 };
static const DWORD kAsyncTime     = 0x0086AE20;   // cdecl() -> ms, the time FaceCamera passes to SetFacing
static const BYTE  kAsyncTimeSig[] = { 0x8B, 0x0D, 0x9C, 0x15, 0xD4, 0x00, 0xE9 };
static const DWORD kFacingGate    = 0x005FA6B0;   // SetFacing's "may turn now?", thiscall(ic) -> int (diagnostics only)
static const BYTE  kFacingGateSig[] = { 0xA1, 0x3C, 0x12, 0xCA, 0x00, 0x53, 0x56, 0x68, 0xD6, 0x08 };
static const float kPi            = 3.14159265f;
static const DWORD kGetActiveGuid = 0x004D3790;
static const BYTE  kGetActiveSig[] = { 0x64, 0x8B, 0x0D, 0x2C, 0x00, 0x00, 0x00, 0xA1 };
static const DWORD kObjectPtr     = 0x004D4DB0;
static const BYTE  kObjectPtrSig[] = { 0x55, 0x8B, 0xEC, 0x64, 0x8B, 0x0D, 0x2C };
static const DWORD kExecute       = 0x00819210;
static const BYTE  kExecuteSig[]  = { 0x55, 0x8B, 0xEC, 0x51, 0x83, 0x05, 0xA0, 0x13, 0xD4, 0x00, 0x01 };

static const DWORD kCVarRegister  = 0x00767FC0;   // cdecl, 9 args (nametag.cpp)
static const BYTE  kCVarRegSig[]  = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08, 0x53 };
static const DWORD kCVarLookup    = 0x00767460;   // cdecl(name) -> CVar* or 0 (Lua GetCVar)
static const BYTE  kCVarLookupSig[] = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x85, 0xC0 };
static const int   kCVarValue     = 0x28;         // char* current value (GetCVar 0x51008B)

static const DWORD kInputControl  = 0x00C24954;   // CGInputControl*
static const DWORD kTimeMs        = 0x00B499A4;
static const DWORD kTaint         = 0x00D4139C;

static const DWORD kBitForward    = 0x10;
static const DWORD kBitBack       = 0x20;
static const DWORD kBitLeft       = 0x40;
static const DWORD kBitRight      = 0x80;
static const DWORD kBitJoyCamera  = 0x2000000;    // the joystick's "left mouse button"

typedef void  (__thiscall *InputUpdate_t)(void* ic, float dt);
typedef int   (__thiscall *SetControl_t)(void* ic, DWORD bit, int start, DWORD timeMs, int arg);
typedef void* (__cdecl    *GetCamera_t)();
typedef void  (__thiscall *MouseMove_t)(void* cam, float dx, float dy, float* out);
typedef int   (__thiscall *Steer_t)(void* ic, void* player);
typedef void  (__thiscall *FaceCamera_t)(void* cam);
typedef void  (__thiscall *SetFacing_t)(void* ic, DWORD timeMs, float facing);
typedef void  (__thiscall *UnitSetFacing_t)(void* unit, DWORD timeMs, float facing);
typedef void  (__thiscall *CamLockYaw_t)(void* cam);
typedef DWORD (__cdecl    *AsyncTime_t)();
typedef int   (__thiscall *FacingGate_t)(void* ic);
typedef unsigned __int64 (__cdecl *GetActiveGuid_t)();
typedef void* (__cdecl    *ObjectPtr_t)(DWORD lo, DWORD hi, DWORD typeMask, const char* file, int line);
typedef void  (__cdecl    *Execute_t)(const char* code, const char* source, int taint);
typedef void* (__cdecl    *CVarRegister_t)(const char* name, int unknown, int flags, const char* def,
                                         void* callback, int category, int unk0, int userArg, int unk1);
typedef void* (__cdecl    *CVarLookup_t)(const char* name);

// ------------------------------------------------------------------ XInput
// The struct layout of <xinput.h>, declared here so the DLL links nothing new:
// the library is loaded on the first frame (never in DllMain).
struct PadGamepad { WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };
struct PadState   { DWORD packet; PadGamepad pad; };
typedef DWORD (WINAPI *XInputGetState_t)(DWORD user, PadState* state);

enum {
    PAD_DUP = 0x0001, PAD_DDOWN = 0x0002, PAD_DLEFT = 0x0004, PAD_DRIGHT = 0x0008,
    PAD_START = 0x0010, PAD_BACK = 0x0020, PAD_LS = 0x0040, PAD_RS = 0x0080,
    PAD_LB = 0x0100, PAD_RB = 0x0200, PAD_A = 0x1000, PAD_B = 0x2000,
    PAD_X = 0x4000, PAD_Y = 0x8000,
};

struct ButtonDef { const char* name; WORD mask; };
static const ButtonDef kButtons[] = {
    { "A", PAD_A }, { "B", PAD_B }, { "X", PAD_X }, { "Y", PAD_Y },
    { "LB", PAD_LB }, { "RB", PAD_RB }, { "BACK", PAD_BACK }, { "START", PAD_START },
    { "LS", PAD_LS }, { "RS", PAD_RS },
    { "DPADUP", PAD_DUP }, { "DPADDOWN", PAD_DDOWN }, { "DPADLEFT", PAD_DLEFT }, { "DPADRIGHT", PAD_DRIGHT },
};
static const int kNumButtons = sizeof(kButtons) / sizeof(kButtons[0]);
static const int kNumLayers  = 4;                 // none, LT, RT, LT+RT
static const char* const kLayerPrefix[kNumLayers] = { "", "LT+", "RT+", "LT+RT+" };

// Default layout. Any key in [GamePadBindings] replaces one of these; a key set
// to nothing (or NONE) unbinds it. Commands are Bindings.xml names, plus the
// pad's own CURSOR (toggle cursor mode), CLICK and RIGHTCLICK (mouse buttons).
struct DefaultBind { const char* key; const char* command; };
static const DefaultBind kDefaults[] = {
    { "A",            "JUMP" },
    { "X",            "ACTIONBUTTON1" },
    { "B",            "ACTIONBUTTON2" },
    { "Y",            "ACTIONBUTTON3" },
    { "RB",           "ACTIONBUTTON4" },
    { "DPADUP",       "ACTIONBUTTON5" },
    { "DPADRIGHT",    "ACTIONBUTTON6" },
    { "DPADDOWN",     "ACTIONBUTTON7" },
    { "DPADLEFT",     "ACTIONBUTTON8" },
    { "LB",           "TARGETNEARESTENEMY" },
    { "LS",           "TOGGLEAUTORUN" },
    { "RS",           "INTERACTTARGET" },
    { "START",        "TOGGLEGAMEMENU" },
    { "BACK",         "CURSOR" },

    { "LT+X",         "ACTIONBUTTON9" },
    { "LT+B",         "ACTIONBUTTON10" },
    { "LT+Y",         "ACTIONBUTTON11" },
    { "LT+RB",        "ACTIONBUTTON12" },
    { "LT+A",         "MULTIACTIONBAR1BUTTON1" },
    { "LT+DPADUP",    "MULTIACTIONBAR1BUTTON2" },
    { "LT+DPADRIGHT", "MULTIACTIONBAR1BUTTON3" },
    { "LT+DPADDOWN",  "MULTIACTIONBAR1BUTTON4" },
    { "LT+DPADLEFT",  "MULTIACTIONBAR1BUTTON5" },
    { "LT+LB",        "TARGETPREVIOUSENEMY" },
    { "LT+RS",        "ASSISTTARGET" },
    { "LT+START",     "TOGGLEWORLDMAP" },
    { "LT+BACK",      "OPENALLBAGS" },

    { "RT+X",         "MULTIACTIONBAR2BUTTON1" },
    { "RT+B",         "MULTIACTIONBAR2BUTTON2" },
    { "RT+Y",         "MULTIACTIONBAR2BUTTON3" },
    { "RT+RB",        "MULTIACTIONBAR2BUTTON4" },
    { "RT+A",         "MULTIACTIONBAR2BUTTON5" },
    { "RT+DPADUP",    "MULTIACTIONBAR2BUTTON6" },
    { "RT+DPADRIGHT", "MULTIACTIONBAR2BUTTON7" },
    { "RT+DPADDOWN",  "MULTIACTIONBAR2BUTTON8" },
    { "RT+DPADLEFT",  "MULTIACTIONBAR2BUTTON9" },
    { "RT+LB",        "TARGETNEARESTFRIEND" },
    { "RT+RS",        "TARGETSELF" },
    { "RT+START",     "TOGGLESPELLBOOK" },
    { "RT+BACK",      "TOGGLECHARACTER0" },

    { "LT+RT+X",         "MULTIACTIONBAR3BUTTON1" },
    { "LT+RT+B",         "MULTIACTIONBAR3BUTTON2" },
    { "LT+RT+Y",         "MULTIACTIONBAR3BUTTON3" },
    { "LT+RT+RB",        "MULTIACTIONBAR3BUTTON4" },
    { "LT+RT+A",         "MULTIACTIONBAR3BUTTON5" },
    { "LT+RT+DPADUP",    "MULTIACTIONBAR3BUTTON6" },
    { "LT+RT+DPADDOWN",  "MULTIACTIONBAR3BUTTON8" },
    { "LT+RT+LB",        "MULTIACTIONBAR3BUTTON7" },
    // WoW Forever: both modifiers held + D-pad right / left = next / previous page
    { "LT+RT+DPADRIGHT", "NEXTACTIONPAGE" },
    { "LT+RT+DPADLEFT",  "PREVIOUSACTIONPAGE" },
};

// ------------------------------------------------------------------ settings
static char  g_dir[MAX_PATH];
static int   g_enabled      = 1;
static int   g_debug        = 0;
static float g_leftDead     = 0.24f;   // radial deadzone, 0..1 of full tilt
static float g_rightDead    = 0.20f;
static float g_cameraSpeed  = 1.0f;    // x the client's own joystick rate (800/600 per sec)
static float g_cameraCurve  = 1.6f;    // response exponent: >1 = finer near the centre
static int   g_invertY      = 0;
static int   g_followCamera = 1;       // FaceMovement=0: while moving, the character turns with the camera
static int   g_faceMovement = 1;       // the character turns to the stick direction and runs forward
static float g_triggerOn    = 0.30f;   // LT / RT count as held above this
static float g_cursorSpeed  = 1.2f;    // window heights per second at full tilt
static int   g_hud          = 1;       // CenturionGamePadHUD.lua shows the controller action bars
static float g_hudScale     = 1.0f;    // and at this size (both only stored here, for the page)
static char  g_bind[kNumButtons][kNumLayers][64];

// ------------------------------------------------------------------ state
static InputUpdate_t   pInputUpdate;
static SetControl_t    pSetControl;
static GetCamera_t     pGetCamera;
static MouseMove_t     pMouseMove;
static Steer_t         pSteer;
static FaceCamera_t    pFaceCamera;
static SetFacing_t     pSetFacing;
static UnitSetFacing_t pUnitSetFacing;
static CamLockYaw_t    pCamLockYaw;
static AsyncTime_t     pAsyncTime;
static FacingGate_t    pFacingGate;
static int   g_faceLogs = 0;                // diagnostic lines written this session
static DWORD g_faceLogNext = 0;
static GetActiveGuid_t pGetActiveGuid;
static ObjectPtr_t     pObjectPtr;
static Execute_t       pExecute;

static XInputGetState_t pXInputGetState;
static int   g_xinputTried   = 0;
static int   g_slot          = -1;     // connected pad, -1 = none
static DWORD g_nextScanMs    = 0;
static WORD  g_prevButtons   = 0;
static int   g_lt = 0, g_rt  = 0;      // modifier state (with hysteresis)
static char  g_held[kNumButtons][64];  // the command each held button pressed
static int   g_heldLayer[kNumButtons]; // and the layer it was pressed in
static int   g_stateSent = -2;         // gamepadState as last set (-1 = no pad, else the layer)
static int   g_stateCVars = 0;         // gamepadState / gamepadMenu registered
static int   g_menuButton = -1;        // a D-pad button held in a menu (repeats)
static DWORD g_menuRepeatMs = 0;
static DWORD g_moveBits      = 0;      // movement bits this module set
static int   g_camHeld       = 0;      // this module holds the joystick-camera bit
static DWORD g_camLastWant   = 0;
static int   g_cursorMode    = 0;
static float g_cursorAccX = 0, g_cursorAccY = 0;
static int   g_faults        = 0;

// ------------------------------------------------------------------ helpers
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
    int len = _snprintf_s(line, sizeof(line), _TRUNCATE, "[gamepad pid%lu] %s\r\n",
                          GetCurrentProcessId(), msg);
    if (len < 0) return;
    HANDLE h = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w = 0;
    WriteFile(h, line, (DWORD)len, &w, NULL);
    CloseHandle(h);
}

static bool VerifySig(DWORD addr, const BYTE* sig, size_t n, const char* name)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery((void*)addr, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
        Log("0x%08X (%s) not readable - disabled", addr, name);
        return false;
    }
    if (memcmp((void*)addr, sig, n) != 0) {
        Log("0x%08X (%s) signature mismatch - disabled (wrong Wow.exe build?)", addr, name);
        return false;
    }
    return true;
}

static float ReadFloat(const char* ini, const char* key, float def)
{
    char def_s[32], buf[64];
    _snprintf_s(def_s, sizeof(def_s), _TRUNCATE, "%g", def);
    GetPrivateProfileStringA("GamePad", key, def_s, buf, sizeof(buf), ini);
    char* semi = strchr(buf, ';');              // tolerate trailing ini comments
    if (semi) *semi = 0;
    return (float)atof(buf);
}

// A command is a Bindings.xml name: letters, digits, underscore. Anything else
// (quotes in particular - it goes into a Lua string) is refused.
static void CleanCommand(char* s)
{
    char* semi = strchr(s, ';');
    if (semi) *semi = 0;
    char out[64];
    int n = 0;
    for (const char* c = s; *c && n < 63; ++c) {
        if (*c == ' ' || *c == '\t') continue;
        if (!((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') ||
              (*c >= '0' && *c <= '9') || *c == '_')) { n = 0; break; }
        out[n++] = (*c >= 'a' && *c <= 'z') ? char(*c - 32) : *c;
    }
    out[n] = 0;
    if (strcmp(out, "NONE") == 0) out[0] = 0;
    strcpy_s(s, 64, out);
}

static bool RunLua(const char* code)
{
    DWORD* taint = (DWORD*)kTaint;
    DWORD saved = *taint;
    *taint = 0;
    bool ok = true;
    __try {
        pExecute(code, "CenturionGamePad", 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
        if (g_faults++ < 5) Log("lua faulted (0x%08lX): %s", GetExceptionCode(), code);
    }
    *taint = saved;
    return ok;
}

static void SendMouse(DWORD flags)
{
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = flags;
    SendInput(1, &in, sizeof(in));
}

static void Press(const char* cmd)
{
    if (!cmd[0]) return;
    if (strcmp(cmd, "CURSOR") == 0) {
        g_cursorMode = !g_cursorMode;
        g_cursorAccX = g_cursorAccY = 0;
        if (g_debug) Log("cursor mode %s", g_cursorMode ? "on" : "off");
        return;
    }
    if (strcmp(cmd, "CLICK") == 0)      { SendMouse(MOUSEEVENTF_LEFTDOWN);  return; }
    if (strcmp(cmd, "RIGHTCLICK") == 0) { SendMouse(MOUSEEVENTF_RIGHTDOWN); return; }
    char code[128];
    _snprintf_s(code, sizeof(code), _TRUNCATE, "RunBinding(\"%s\")", cmd);
    RunLua(code);
    if (g_debug) Log("down %s", cmd);
}

static void Release(const char* cmd)
{
    if (!cmd[0] || strcmp(cmd, "CURSOR") == 0) return;
    if (strcmp(cmd, "CLICK") == 0)      { SendMouse(MOUSEEVENTF_LEFTUP);  return; }
    if (strcmp(cmd, "RIGHTCLICK") == 0) { SendMouse(MOUSEEVENTF_RIGHTUP); return; }
    char code[128];
    _snprintf_s(code, sizeof(code), _TRUNCATE, "RunBinding(\"%s\",\"up\")", cmd);
    RunLua(code);
}

// The launcher's WowPadX pack (WowPad, a version.dll proxy) reads the same pad.
// Both acting on it doubles every input, so this module stays idle while that
// DLL is loaded. Recognised by its own "wowpad.ini" string in the image.
static bool WowPadLoaded()
{
    HMODULE h = GetModuleHandleA("version.dll");
    if (!h) return false;
    bool found = false;
    __try {
        BYTE* base = (BYTE*)h;
        IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)base;
        IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
        IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
        static const char kTag[] = "wowpad.ini";
        for (int s = 0; s < nt->FileHeader.NumberOfSections && !found; ++s) {
            BYTE* p = base + sec[s].VirtualAddress;
            DWORD n = sec[s].Misc.VirtualSize;
            for (DWORD i = 0; i + sizeof(kTag) - 1 <= n; ++i)
                if (p[i] == 'w' && memcmp(p + i, kTag, sizeof(kTag) - 1) == 0) { found = true; break; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        found = false;
    }
    return found;
}

static void LoadXInput()
{
    g_xinputTried = 1;
    if (WowPadLoaded()) {
        Log("WowPad (version.dll) is loaded and reads the pad too - pad support idle; "
            "turn the launcher's WowPadX option off to use this one");
        return;
    }
    static const char* const kLibs[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
    for (int i = 0; i < 3 && !pXInputGetState; ++i) {
        HMODULE h = LoadLibraryA(kLibs[i]);
        if (h) {
            pXInputGetState = (XInputGetState_t)GetProcAddress(h, "XInputGetState");
            if (pXInputGetState) Log("using %s", kLibs[i]);
        }
    }
    if (!pXInputGetState) Log("no XInput library found - pad support idle");
}

// Radial deadzone; out = direction * rescaled magnitude in 0..1.
static float Stick(SHORT rawX, SHORT rawY, float dead, float* outX, float* outY)
{
    float x = rawX / 32767.0f, y = rawY / 32767.0f;
    float mag = sqrtf(x * x + y * y);
    if (mag <= dead || mag < 1e-4f) { *outX = *outY = 0; return 0; }
    float m = (mag > 1.0f ? 1.0f : mag);
    m = (m - dead) / (1.0f - dead);
    *outX = x / mag * m;
    *outY = y / mag * m;
    return m;
}

// The unit's facing, from its movement data (CMovement at unit+0x788, the
// facing at +0x20 - what CGUnit set facing 0x72EA50 writes through). The
// vtable +0x14C call this used before returned 0 for the player (12-19 log:
// "cur 0.000" while unit+0x7A8 read 3.258), so every turn started from 0
// and the character always faced the same way, toward the camera.
static float pGetFacing(void* unit)
{
    return *(const float*)((const BYTE*)unit + kUnitFacing);
}

static void* ActivePlayer()
{
    unsigned __int64 g = pGetActiveGuid();
    if (!g) return NULL;
    return pObjectPtr(DWORD(g), DWORD(g >> 32), 0x8, "", 0);    // TYPEMASK_UNIT, as 0x5FAB70 asks
}

static bool OurWindowActive()
{
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

// ------------------------------------------------------------------ options
// The Gamepad page under Interface > Game > Centurion (FrameXML
// CenturionGamePad.lua in patch-enUS-A) reads and writes these CVars. They are
// registered without a callback (the client's own CVars do that too: 0x401BA7)
// when the world UI's Lua is built, with the ini's value as the default; Tick
// polls them and copies a change into the setting and into the ini, which is
// what carries it to the next session (Config.wtf is read before they exist).
struct Option { const char* cvar; const char* iniKey; int* i; float* f; float lo, hi; };
static int g_cvarOk = 0;
static DWORD g_nextPollMs = 0;
static Option g_options[] = {
    { "gamepadEnabled",       "Enabled",       &g_enabled,      NULL,           0, 1 },
    { "gamepadFaceMovement",  "FaceMovement",  &g_faceMovement, NULL,           0, 1 },
    { "gamepadFollowCamera",  "FollowCamera",  &g_followCamera, NULL,           0, 1 },
    { "gamepadInvertY",       "InvertY",       &g_invertY,      NULL,           0, 1 },
    { "gamepadCameraSpeed",   "CameraSpeed",   NULL, &g_cameraSpeed,  0.2f, 4.0f },
    { "gamepadLeftDeadzone",  "LeftDeadzone",  NULL, &g_leftDead,     0.05f, 0.6f },
    { "gamepadRightDeadzone", "RightDeadzone", NULL, &g_rightDead,    0.05f, 0.6f },
    { "gamepadCursorSpeed",   "CursorSpeed",   NULL, &g_cursorSpeed,  0.2f, 4.0f },
    { "gamepadHUD",           "HUD",           &g_hud,          NULL,           0, 1 },
    { "gamepadHUDScale",      "HUDScale",      NULL, &g_hudScale,     0.5f, 1.5f },
};
static const int kNumOptions = sizeof(g_options) / sizeof(g_options[0]);

static void FormatOption(const Option& o, char* buf, size_t n)
{
    if (o.i) _snprintf_s(buf, n, _TRUNCATE, "%d", *o.i);
    else     _snprintf_s(buf, n, _TRUNCATE, "%.2f", *o.f);
}

// The button mapping, for the Gamepad Buttons page: one CVar holding every
// slot as "A=JUMP;B=ACTIONBUTTON2;...;LT+A=...;" (all 56, empty = unbound).
// The page rewrites the whole string; "RESET" puts the defaults back. Only
// [A-Z0-9_+=;] ever goes in, so it is safe inside a Lua string.
static const char kBindCVar[] = "gamepadBindings";
static char g_bindSeen[4096];

static const char* DefaultFor(const char* key)
{
    for (size_t d = 0; d < sizeof(kDefaults) / sizeof(kDefaults[0]); ++d)
        if (_stricmp(kDefaults[d].key, key) == 0) return kDefaults[d].command;
    return "";
}

static void SlotKey(int b, int l, char* key, size_t n)
{
    _snprintf_s(key, n, _TRUNCATE, "%s%s", kLayerPrefix[l], kButtons[b].name);
}

static void SerializeBindings(char* out, size_t n)
{
    size_t len = 0;
    out[0] = 0;
    for (int l = 0; l < kNumLayers; ++l)
        for (int b = 0; b < kNumButtons; ++b) {
            char key[32];
            SlotKey(b, l, key, sizeof(key));
            int w = _snprintf_s(out + len, n - len, _TRUNCATE, "%s=%s;", key, g_bind[b][l]);
            if (w < 0) return;
            len += (size_t)w;
        }
}

static void ApplyBindings(const char* v)
{
    char ini[MAX_PATH];
    _snprintf_s(ini, sizeof(ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);
    if (strcmp(v, "RESET") == 0) {
        for (int b = 0; b < kNumButtons; ++b)
            for (int l = 0; l < kNumLayers; ++l) {
                char key[32];
                SlotKey(b, l, key, sizeof(key));
                strcpy_s(g_bind[b][l], sizeof(g_bind[b][l]), DefaultFor(key));
            }
        WritePrivateProfileStringA("GamePadBindings", NULL, NULL, ini);   // drop every override
        Log("button mapping reset to the defaults");
        return;
    }
    char buf[4096];
    strcpy_s(buf, sizeof(buf), v);
    char* ctx = NULL;
    for (char* tok = strtok_s(buf, ";", &ctx); tok; tok = strtok_s(NULL, ";", &ctx)) {
        char* eq = strchr(tok, '=');
        if (!eq) continue;
        *eq = 0;
        char cmd[64];
        strcpy_s(cmd, sizeof(cmd), eq + 1);
        CleanCommand(cmd);
        for (int b = 0; b < kNumButtons; ++b)
            for (int l = 0; l < kNumLayers; ++l) {
                char key[32];
                SlotKey(b, l, key, sizeof(key));
                if (_stricmp(key, tok) != 0 || strcmp(g_bind[b][l], cmd) == 0) continue;
                strcpy_s(g_bind[b][l], sizeof(g_bind[b][l]), cmd);
                // the default is stored as no key at all; anything else explicitly
                WritePrivateProfileStringA("GamePadBindings", key,
                    strcmp(cmd, DefaultFor(key)) == 0 ? NULL : (cmd[0] ? cmd : "NONE"), ini);
                if (g_debug) Log("%s -> %s", key, cmd[0] ? cmd : "(none)");
            }
    }
}

static void PollBindings()
{
    BYTE* cv = (BYTE*)((CVarLookup_t)kCVarLookup)(kBindCVar);
    if (!cv) return;
    const char* v = *(const char**)(cv + kCVarValue);
    if (!v || strcmp(v, g_bindSeen) == 0) return;
    ApplyBindings(v);
    SerializeBindings(g_bindSeen, sizeof(g_bindSeen));
    if (strcmp(v, g_bindSeen) != 0) {               // RESET, or something was cleaned: show the truth
        static char code[4200];
        _snprintf_s(code, sizeof(code), _TRUNCATE, "SetCVar(\"%s\",\"%s\")", kBindCVar, g_bindSeen);
        RunLua(code);
    }
}

void GamePad_WorldLuaReady()
{
    if (!g_cvarOk) return;
    CVarRegister_t reg = (CVarRegister_t)kCVarRegister;
    for (int k = 0; k < kNumOptions; ++k) {
        char def[32];
        FormatOption(g_options[k], def, sizeof(def));
        __try {
            reg(g_options[k].cvar, 0, 0x10, def, NULL, 4, 0, 1, 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("registering %s faulted - options page disabled", g_options[k].cvar);
            g_cvarOk = 0;
            return;
        }
    }
    SerializeBindings(g_bindSeen, sizeof(g_bindSeen));
    __try {
        reg(kBindCVar, 0, 0x10, g_bindSeen, NULL, 4, 0, 1, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("registering %s faulted", kBindCVar);
    }
    // the controller's state for CenturionGamePadHUD.lua, and its "a menu is
    // open" answer back; the value outlives a UI reload, so a fresh UI reads
    // it once instead of waiting to be told again
    __try {
        reg("gamepadState", 0, 0x10, "-1", NULL, 4, 0, 1, 0);
        reg("gamepadMenu", 0, 0x10, "0", NULL, 4, 0, 1, 0);
        g_stateCVars = 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("registering gamepadState faulted");
    }
}

static void PollOptions(DWORD now)
{
    if (!g_cvarOk || (int)(now - g_nextPollMs) < 0) return;
    g_nextPollMs = now + 250;
    char ini[MAX_PATH];
    ini[0] = 0;
    for (int k = 0; k < kNumOptions; ++k) {
        Option& o = g_options[k];
        BYTE* cv = (BYTE*)((CVarLookup_t)kCVarLookup)(o.cvar);
        if (!cv) continue;
        const char* v = *(const char**)(cv + kCVarValue);
        if (!v || !*v) continue;
        float x = (float)atof(v);
        if (x < o.lo) x = o.lo;
        if (x > o.hi) x = o.hi;
        bool changed;
        if (o.i) { int n = x >= 0.5f ? 1 : 0; changed = n != *o.i; *o.i = n; }
        else     { changed = fabsf(x - *o.f) > 0.001f; *o.f = x; }
        if (!changed) continue;
        if (!ini[0]) _snprintf_s(ini, sizeof(ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);
        char buf[32];
        FormatOption(o, buf, sizeof(buf));
        WritePrivateProfileStringA("GamePad", o.iniKey, buf, ini);
        if (g_debug) Log("%s -> %s", o.cvar, buf);
    }
    PollBindings();
}

// ------------------------------------------------------------------ per frame
static void SetMoveBit(void* ic, DWORD bit, bool want, DWORD now)
{
    DWORD bits = *(DWORD*)((BYTE*)ic + 4);
    if (want) {
        if (!(bits & bit))
            pSetControl(ic, bit, 1, now, 0);
        g_moveBits |= bit;
    } else if (g_moveBits & bit) {
        if (bits & bit)
            pSetControl(ic, bit, 0, now, 0);
        g_moveBits &= ~bit;
    }
}

// CenturionGamePadHUD.lua is told only when something changes: the state
// (-1 no controller, else the layer held) into the gamepadState CVar and to
// its handler, and each press for the slot's look. Nothing is sent while
// the state stays the same.
static void PadStateSet(int state)
{
    if (!g_stateCVars || state == g_stateSent) return;
    g_stateSent = state;
    char code[160];
    _snprintf_s(code, sizeof(code), _TRUNCATE,
        "SetCVar(\"gamepadState\",\"%d\") if CenturionGamePadHUD_SetState then CenturionGamePadHUD_SetState(%d) end",
        state, state);
    RunLua(code);
}

// A window is open and the UI asked for the D-pad (gamepadMenu = 1): read at
// press time only.
static bool MenuOpen()
{
    if (!g_stateCVars || g_cursorMode) return false;
    BYTE* cv = (BYTE*)((CVarLookup_t)kCVarLookup)("gamepadMenu");
    if (!cv) return false;
    const char* v = *(const char**)(cv + kCVarValue);
    return v && v[0] == '1';
}

static bool MenuButton(WORD m)
{
    return m == PAD_DUP || m == PAD_DDOWN || m == PAD_DLEFT || m == PAD_DRIGHT ||
           m == PAD_A || m == PAD_B || m == PAD_X;
}

static void MenuPress(int b)
{
    char code[128];
    _snprintf_s(code, sizeof(code), _TRUNCATE,
        "if CenturionGamePadMenu_Press then CenturionGamePadMenu_Press(\"%s\") end", kButtons[b].name);
    RunLua(code);
}

static void HudPress(int b, int layer, int down)
{
    char code[128];
    _snprintf_s(code, sizeof(code), _TRUNCATE,
        "if CenturionGamePadHUD_Press then CenturionGamePadHUD_Press(\"%s%s\",%d) end",
        kLayerPrefix[layer], kButtons[b].name, down);
    RunLua(code);
}

static void ReleaseAll(void* ic, DWORD now)
{
    if (ic) {
        SetMoveBit(ic, kBitForward, false, now);
        SetMoveBit(ic, kBitBack, false, now);
        SetMoveBit(ic, kBitLeft, false, now);
        SetMoveBit(ic, kBitRight, false, now);
        if (g_camHeld && (*(DWORD*)((BYTE*)ic + 4) & kBitJoyCamera))
            pSetControl(ic, kBitJoyCamera, 0, now, 0);
    }
    g_camHeld = 0;
    g_moveBits = 0;
    for (int b = 0; b < kNumButtons; ++b) {
        if (g_held[b][0]) { Release(g_held[b]); HudPress(b, g_heldLayer[b], 0); }
        g_held[b][0] = 0;
    }
    g_prevButtons = 0;
    g_lt = g_rt = 0;
}

// Turn the active player to `facing` the way SetFacing's normal path does:
// the camera yaw locked once (so the view stays put while the body turns;
// the client lets go when a keyboard turn starts, 0x5FA34F), then the
// unit's own setter, which moves it and sends the facing. Not while
// stunned, and only while the camera is on the player.
static bool TurnPlayer(void* ic, void* cam, void* player, float facing)
{
    BYTE* desc = *(BYTE**)((BYTE*)player + 0xD0);
    if (!desc || (*(DWORD*)(desc + 0xD4) & 0x40000)) return false;        // UNIT_FLAG_STUNNED
    unsigned __int64 g = pGetActiveGuid();
    if (*(DWORD*)((BYTE*)cam + 0x88) != DWORD(g) || *(DWORD*)((BYTE*)cam + 0x8C) != DWORD(g >> 32))
        return false;
    // Lock when the client has no lock of its own, and again whenever the
    // camera has lost it: a relog or a view change (0x606970) gives a fresh
    // camera / zeroes its lock count (+0xAC) while ic+0x44 still says 1.
    if (*(DWORD*)((BYTE*)ic + 0x44) == 0 || *(int*)((BYTE*)cam + 0xAC) <= 0) {
        pCamLockYaw(cam);
        *(DWORD*)((BYTE*)ic + 4) &= ~0x40000u;
        *(DWORD*)((BYTE*)ic + 0x44) = 1;
    }
    pUnitSetFacing(player, pAsyncTime(), facing);
    return true;
}

static void Tick(void* ic, float dt)
{
    DWORD now = *(DWORD*)kTimeMs;
    PollOptions(now);
    if (!g_enabled) {                              // turned off on the options page
        if (g_moveBits || g_camHeld || g_prevButtons) ReleaseAll(ic, now);
        PadStateSet(-1);
        return;
    }
    if (!g_xinputTried) LoadXInput();
    if (!pXInputGetState || !ic) return;

    if (dt < 0 || dt > 0.25f) dt = 0.25f;

    // find a pad: a disconnected slot is slow to query, so scan every 2 s
    PadState st;
    if (g_slot < 0) {
        PadStateSet(-1);
        if ((int)(now - g_nextScanMs) < 0) return;
        g_nextScanMs = now + 2000;
        for (int i = 0; i < 4; ++i) {
            memset(&st, 0, sizeof(st));
            if (pXInputGetState(i, &st) == ERROR_SUCCESS) { g_slot = i; Log("pad %d connected", i); break; }
        }
        if (g_slot < 0) return;
    }
    memset(&st, 0, sizeof(st));
    if (pXInputGetState(g_slot, &st) != ERROR_SUCCESS) {
        Log("pad %d disconnected", g_slot);
        g_slot = -1;
        ReleaseAll(ic, now);
        PadStateSet(-1);
        return;
    }

    // alt-tabbed: XInput keeps reading the pad, the game must not act on it
    if (!OurWindowActive()) {
        ReleaseAll(ic, now);
        g_menuButton = -1;
        PadStateSet(0);                            // still connected: the HUD stays
        return;
    }

    const PadGamepad& p = st.pad;

    // ---- modifiers (LT / RT) with hysteresis
    float lt = p.lt / 255.0f, rt = p.rt / 255.0f;
    g_lt = g_lt ? (lt > g_triggerOn * 0.7f) : (lt > g_triggerOn);
    g_rt = g_rt ? (rt > g_triggerOn * 0.7f) : (rt > g_triggerOn);
    int layer = (g_lt ? 1 : 0) | (g_rt ? 2 : 0);
    PadStateSet(layer);

    // ---- buttons: the layer is read at press time; the release goes to the
    // command that was pressed even if the trigger was let go in between
    WORD cur = p.buttons, prev = g_prevButtons;
    for (int b = 0; b < kNumButtons; ++b) {
        WORD m = kButtons[b].mask;
        if ((cur & m) && !(prev & m)) {
            if (layer == 0 && MenuButton(m) && MenuOpen()) {
                // a window is open: the D-pad, A, B and X work its buttons
                g_held[b][0] = 0;
                MenuPress(b);
                bool dpad = (m & (PAD_DUP | PAD_DDOWN | PAD_DLEFT | PAD_DRIGHT)) != 0;
                g_menuButton = dpad ? b : -1;
                g_menuRepeatMs = now + 400;
                continue;
            }
            const char* cmd = g_bind[b][layer];
            if (g_cursorMode && layer == 0 && m == PAD_A) cmd = "CLICK";
            if (g_cursorMode && layer == 0 && m == PAD_B) cmd = "RIGHTCLICK";
            strcpy_s(g_held[b], sizeof(g_held[b]), cmd);
            g_heldLayer[b] = layer;
            Press(g_held[b]);
            if (g_held[b][0]) HudPress(b, layer, 1);
        } else if (!(cur & m) && (prev & m)) {
            if (b == g_menuButton) g_menuButton = -1;
            if (g_held[b][0]) {
                Release(g_held[b]);
                HudPress(b, g_heldLayer[b], 0);
            }
            g_held[b][0] = 0;
        }
    }
    g_prevButtons = cur;
    // a D-pad direction held in a menu repeats
    if (g_menuButton >= 0 && (cur & kButtons[g_menuButton].mask) && (int)(now - g_menuRepeatMs) >= 0) {
        g_menuRepeatMs = now + 110;
        MenuPress(g_menuButton);
    }

    // ---- left stick
    float lx, ly;
    float lm = Stick(p.lx, p.ly, g_leftDead, &lx, &ly);
    void* cam = pGetCamera();
    void* player = lm > 0 ? ActivePlayer() : NULL;
    bool moving = lm > 0;
    bool faced = false;
    if (moving && g_faceMovement && cam && player) {
        // modern-client movement: the character turns to the stick's direction
        // (relative to the camera) and runs forward - stick down runs toward the
        // camera instead of backpedaling. The joystick-camera bit must be off
        // first: with it held, starting forward turns the player to the camera.
        DWORD bits = *(DWORD*)((BYTE*)ic + 4);
        if (g_camHeld) {
            if (bits & kBitJoyCamera)
                pSetControl(ic, kBitJoyCamera, 0, now, 0);
            g_camHeld = 0;
        }
        const float* m = (const float*)((BYTE*)cam + kCamMatrix);   // row 0 = forward
        float camYaw = atan2f(m[1], m[0]);
        float want = camYaw + atan2f(-lx, ly);                       // right = clockwise
        float cur = pGetFacing(player);
        float diff = want - cur;
        while (diff > kPi) diff -= 2 * kPi;
        while (diff < -kPi) diff += 2 * kPi;
        // straight to the stick's direction, no turn rate (the owner, 12-19)
        if (fabsf(diff) > 0.002f) {
            float f = cur + diff;
            if (f < 0) f += 2 * kPi; else if (f >= 2 * kPi) f -= 2 * kPi;
            bool turned = TurnPlayer(ic, cam, player, f);
            if (g_faceLogs < 30 && (int)(now - g_faceLogNext) >= 0) {
                g_faceLogNext = now + 400;
                ++g_faceLogs;
                DWORD* pBits = (DWORD*)((BYTE*)ic + 4);
                DWORD saved = *pBits;
                *pBits |= kBitJoyCamera;
                int gate = 0;
                __try { gate = pFacingGate(ic); } __except (EXCEPTION_EXECUTE_HANDLER) { gate = -1; }
                *pBits = (*pBits & ~kBitJoyCamera) | (saved & kBitJoyCamera);
                Log("face: stick %.2f,%.2f camYaw %.3f want %.3f cur %.3f set %.3f -> %.3f turned %d gate %d lock %d cam98 %08lX",
                    lx, ly, camYaw, want, cur, f, pGetFacing(player),
                    turned ? 1 : 0, gate, *(int*)((BYTE*)ic + 0x44), *(DWORD*)((BYTE*)cam + 0x98));
            }
        }
        SetMoveBit(ic, kBitForward, true, now);
        SetMoveBit(ic, kBitBack, false, now);
        SetMoveBit(ic, kBitLeft, false, now);
        SetMoveBit(ic, kBitRight, false, now);
        faced = true;
    }
    if (!faced) {
        // the movement keys, eight directions (FaceMovement=0, or no camera)
        bool fwd = false, back = false, left = false, right = false;
        if (lm > 0) {
            float nx = lx / lm, ny = ly / lm;          // unit direction
            const float s = 0.3827f;                   // sin 22.5 deg: 8 sectors
            fwd = ny > s; back = ny < -s; right = nx > s; left = nx < -s;
        }
        SetMoveBit(ic, kBitForward, fwd, now);
        SetMoveBit(ic, kBitBack, back, now);
        SetMoveBit(ic, kBitLeft, left, now);
        SetMoveBit(ic, kBitRight, right, now);
        moving = fwd || back || left || right;
    }

    // ---- right stick
    float rx, ry;
    float rm = Stick(p.rx, p.ry, g_rightDead, &rx, &ry);
    if (rm > 0) {                                   // response curve on the magnitude
        float k = powf(rm, g_cameraCurve) / rm;
        rx *= k; ry *= k;
    }

    if (g_cursorMode) {
        // the stick is the mouse pointer, inside the game window
        if (g_camHeld) {
            if (*(DWORD*)((BYTE*)ic + 4) & kBitJoyCamera)
                pSetControl(ic, kBitJoyCamera, 0, now, 0);
            g_camHeld = 0;
        }
        if (rm > 0) {
            HWND hwnd = GetForegroundWindow();
            RECT rc;
            POINT pt;
            if (GetClientRect(hwnd, &rc) && GetCursorPos(&pt)) {
                float pxPerSec = g_cursorSpeed * float(rc.bottom - rc.top);
                g_cursorAccX += rx * pxPerSec * dt;
                g_cursorAccY -= ry * pxPerSec * dt;   // stick up = pointer up
                int dx = (int)g_cursorAccX, dy = (int)g_cursorAccY;
                g_cursorAccX -= dx; g_cursorAccY -= dy;
                POINT tl = { rc.left, rc.top }, br = { rc.right - 1, rc.bottom - 1 };
                ClientToScreen(hwnd, &tl);
                ClientToScreen(hwnd, &br);
                int x = pt.x + dx, y = pt.y + dy;
                if (x < tl.x) x = tl.x; if (x > br.x) x = br.x;
                if (y < tl.y) y = tl.y; if (y > br.y) y = br.y;
                if (dx || dy) SetCursorPos(x, y);
            }
        }
        return;
    }

    if (!cam) return;

    // facing the stick: the right stick turns the camera directly (the bit
    // would make the movement start turn the player to the camera)
    if (faced) {
        if (rm > 0)
            pMouseMove(cam, rx * 800.0f * dt * g_cameraSpeed,
                       ry * 600.0f * dt * g_cameraSpeed * (g_invertY ? -1.0f : 1.0f), NULL);
        return;
    }

    // the joystick-camera bit: held while the stick turns the camera, and while
    // moving with FaceMovement=0 (so the character steers with the camera, as
    // with the left mouse button held); let go 100 ms after neither
    bool want = rm > 0 || (moving && g_followCamera);
    DWORD bits = *(DWORD*)((BYTE*)ic + 4);
    if (want) {
        if (!(bits & kBitJoyCamera))
            pSetControl(ic, kBitJoyCamera, 1, now, 0);
        g_camHeld = 1;
        g_camLastWant = now;
    } else if (g_camHeld && now - g_camLastWant > 100) {
        if (bits & kBitJoyCamera)
            pSetControl(ic, kBitJoyCamera, 0, now, 0);
        g_camHeld = 0;
    }
    if (!g_camHeld) return;

    if (rm > 0) {
        float dx = rx * 800.0f * dt * g_cameraSpeed;
        float dy = ry * 600.0f * dt * g_cameraSpeed * (g_invertY ? -1.0f : 1.0f);
        pMouseMove(cam, dx, dy, NULL);
    }
    if (!player) player = ActivePlayer();
    if (player && pSteer(ic, player))
        pFaceCamera(cam);
}

// The re-pointed call: thiscall(ic, float dt) ret 4 == fastcall(ic, edx, dt).
static void __fastcall FrameHook(void* ic, void* /*edx*/, float dt)
{
    pInputUpdate(ic, dt);
    __try {
        Tick(*(void**)kInputControl, dt);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (g_faults++ < 5) Log("tick faulted (0x%08lX)", GetExceptionCode());
    }
}

// ------------------------------------------------------------------ setup
void GamePad_LoadSettings(const char* dir)
{
    strcpy_s(g_dir, sizeof(g_dir), dir ? dir : "");
    char ini[MAX_PATH];
    _snprintf_s(ini, sizeof(ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);

    g_enabled      = GetPrivateProfileIntA("GamePad", "Enabled", 1, ini);
    g_debug        = GetPrivateProfileIntA("GamePad", "Debug", 0, ini);
    g_invertY      = GetPrivateProfileIntA("GamePad", "InvertY", 0, ini);
    g_followCamera = GetPrivateProfileIntA("GamePad", "FollowCamera", 1, ini);
    g_faceMovement = GetPrivateProfileIntA("GamePad", "FaceMovement", 1, ini);
    g_leftDead     = ReadFloat(ini, "LeftDeadzone", 0.24f);
    g_rightDead    = ReadFloat(ini, "RightDeadzone", 0.20f);
    g_cameraSpeed  = ReadFloat(ini, "CameraSpeed", 1.0f);
    g_cameraCurve  = ReadFloat(ini, "CameraCurve", 1.6f);
    g_triggerOn    = ReadFloat(ini, "TriggerThreshold", 0.30f);
    g_cursorSpeed  = ReadFloat(ini, "CursorSpeed", 1.2f);
    g_hud          = GetPrivateProfileIntA("GamePad", "HUD", 1, ini);
    g_hudScale     = ReadFloat(ini, "HUDScale", 1.0f);
    if (g_leftDead < 0 || g_leftDead > 0.9f) g_leftDead = 0.24f;
    if (g_rightDead < 0 || g_rightDead > 0.9f) g_rightDead = 0.20f;
    if (g_cameraCurve < 0.5f || g_cameraCurve > 4.0f) g_cameraCurve = 1.6f;

    memset(g_bind, 0, sizeof(g_bind));
    for (int b = 0; b < kNumButtons; ++b)
        for (int l = 0; l < kNumLayers; ++l) {
            char key[32];
            SlotKey(b, l, key, sizeof(key));
            GetPrivateProfileStringA("GamePadBindings", key, DefaultFor(key), g_bind[b][l], 64, ini);
            CleanCommand(g_bind[b][l]);
        }
}

void GamePad_Install()
{
    if (!VerifySig(kSiteFrameSigAt, kSiteFrameSig, sizeof(kSiteFrameSig), "input update call") ||
        !VerifySig(kSetControl, kSetControlSig, sizeof(kSetControlSig), "SetControl") ||
        !VerifySig(kGetCamera, kGetCameraSig, sizeof(kGetCameraSig), "GetCamera") ||
        !VerifySig(kMouseMove, kMouseMoveSig, sizeof(kMouseMoveSig), "CGCamera::MouseMove") ||
        !VerifySig(kSteer, kSteerSig, sizeof(kSteerSig), "Steer") ||
        !VerifySig(kFaceCamera, kFaceCameraSig, sizeof(kFaceCameraSig), "FaceCamera") ||
        !VerifySig(kSetFacing, kSetFacingSig, sizeof(kSetFacingSig), "SetFacing") ||
        !VerifySig(kUnitSetFacing, kUnitSetFacingSig, sizeof(kUnitSetFacingSig), "CGUnit set facing") ||
        !VerifySig(kCamLockYaw, kCamLockYawSig, sizeof(kCamLockYawSig), "camera yaw lock") ||
        !VerifySig(kAsyncTime, kAsyncTimeSig, sizeof(kAsyncTimeSig), "async time") ||
        !VerifySig(kFacingGate, kFacingGateSig, sizeof(kFacingGateSig), "facing gate") ||
        !VerifySig(kGetActiveGuid, kGetActiveSig, sizeof(kGetActiveSig), "GetActiveGuid") ||
        !VerifySig(kObjectPtr, kObjectPtrSig, sizeof(kObjectPtrSig), "ObjectPtr") ||
        !VerifySig(kExecute, kExecuteSig, sizeof(kExecuteSig), "FrameScript_Execute")) {
        g_enabled = 0;
        return;
    }
    g_cvarOk = VerifySig(kCVarRegister, kCVarRegSig, sizeof(kCVarRegSig), "CVar::Register") &&
               VerifySig(kCVarLookup, kCVarLookupSig, sizeof(kCVarLookupSig), "CVar lookup");
    pInputUpdate   = (InputUpdate_t)kInputUpdate;
    pSetControl    = (SetControl_t)kSetControl;
    pGetCamera     = (GetCamera_t)kGetCamera;
    pMouseMove     = (MouseMove_t)kMouseMove;
    pSteer         = (Steer_t)kSteer;
    pFaceCamera    = (FaceCamera_t)kFaceCamera;
    pSetFacing     = (SetFacing_t)kSetFacing;
    pUnitSetFacing = (UnitSetFacing_t)kUnitSetFacing;
    pCamLockYaw    = (CamLockYaw_t)kCamLockYaw;
    pAsyncTime     = (AsyncTime_t)kAsyncTime;
    pFacingGate    = (FacingGate_t)kFacingGate;
    pGetActiveGuid = (GetActiveGuid_t)kGetActiveGuid;
    pObjectPtr     = (ObjectPtr_t)kObjectPtr;
    pExecute       = (Execute_t)kExecute;

    BYTE* p = (BYTE*)kSiteFrame;
    DWORD old = 0;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) {
        Log("VirtualProtect failed at 0x%08X - disabled", kSiteFrame);
        g_enabled = 0;
        return;
    }
    *(DWORD*)(p + 1) = (DWORD)&FrameHook - (kSiteFrame + 5);
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);

    Log("installed at 0x%08X (deadzones %.2f/%.2f, camera x%.2f curve %.2f, invertY=%d, follow=%d)",
        kSiteFrame, g_leftDead, g_rightDead, g_cameraSpeed, g_cameraCurve, g_invertY, g_followCamera);
}
