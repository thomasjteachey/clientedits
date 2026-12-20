// atmosphere.cpp - height fog, ground mist, volumetric light and soft particles
// for the 3.3.5a world: the "Height fog", "Ground mist", "Sun shafts and glow"
// and "Soft particles" controls on Video Options > Centurion Graphics > World.
// [Atmosphere]; all follow the centurionGraphics master switch.
//
// GROUND MIST ([Atmosphere] GroundMist, GroundMistStrength)
//   Right after the height fog: a thin layer of mist lying on the ground round
//   the player (atmosphere_shaders.hlsl PS_Mist). Its density falls off within
//   a couple of yards above the player's feet (unit +0x798..+0x7A0, read with
//   the outdoors test), drifts in slow world-space wisps, and ends some 25-45 yd
//   from the player; each view ray is marched (12 steps) only through the part
//   of it inside the layer. In the game's fog colour lit a little by the direct
//   light. Outdoors only (the player's flag, as the fog), none under water or
//   in thick close fog. Not the height fog: that one follows the camera and
//   covers valleys far away; this one stays at your feet.
//
// VOLUMETRIC LIGHT (god rays and light in the air)
//   After the height fog: a half-size march along each view ray
//   (atmosphere_shaders.hlsl PS_Volume) adds the sunlight scattered toward the
//   eye wherever lighting.cpp's sun shadow atlas says the air is lit, and each
//   nearby point light's glow (integrated exactly, not marched); a depth-aware
//   4 x 4 filter screen-blends it over the frame. The inputs come from the
//   lighting pass of the same frame (Lighting_TakeVolume, lighting.h): the
//   shafts need Sun shadows (or Contact shadows, which keep the map), the glow
//   needs Point lights. The air follows the height fog's profile (same base
//   height) with a floor higher up; the shafts fade indoors, under water and at
//   night, the glow does not.
//
// WEATHER ([Weather]; "Heavier rain and snow" and "Wet ground" on the page)
//   The client's weather object says what falls and how hard. While it rains or
//   snows we add our own streaks / flakes after the client's weather pass (a
//   box of particles repeating round the camera in world space, hidden behind
//   geometry by the depth copy). Rain also soaks the world: a wetness that
//   builds up over ~half a minute and dries over ~a minute, drawn before the
//   fog as darkening, puddles, reflections and drop rings on up-facing outdoor
//   surfaces (PS_Wet). Both fade with the player indoors (there is no per-pixel
//   roof test).
//
// HEIGHT FOG
//   Once a frame, after the solid world (and lighting.cpp's AO / shadows) and
//   before the water and particles: a full-screen pass over the world viewport
//   that mixes the game's own fog colour in by an exponential height fog, thick
//   low down (valleys, the ground below you) and thin high up, integrated along
//   each pixel's view ray (atmosphere_shaders.hlsl PS_Fog). It sits on top of the
//   game's distance fog, so both blend toward the same colour. The fog's base
//   height follows the camera: down at once, up slowly (FogRise yd/s), so a
//   valley you climb out of stays foggy below you; a teleport resets it. It
//   fades out when the game's fog ends close (under water, thick zone fog) and
//   indoors. The sky (nothing drawn) is left alone.
//
// SOFT PARTICLES
//   At the same point the depth (INTZ) is copied as linear view z into an R32F
//   texture; the particle passes come later in the frame with that depth buffer
//   still bound, so they read the copy, never the bound buffer. Inside the
//   game's particle-batch and ribbon passes (call sites below), every blended
//   draw runs with copies of its own shaders patched at the byte-code level:
//     vertex shader  writes its clip position to one more texcoord as well
//                    (vs_2_0: oT7; vs_3_0: a new texcoord15 output);
//     pixel shader   writes its colour to a temp, then fades it by
//                    saturate((scene z - particle z) / SoftRange): alpha for
//                    alpha blending, colour for additive, toward white / grey
//                    for modulate / modulate 2x (constants set per draw from
//                    the draw's blend state).
//   The game's shaders are the Particle / Particle_Unlit effects (Shaders\
//   Effects\Particle.wfx: CDiffuse_T1 or Color_T1 + Combiners_Mod, in any of
//   their permutations), so the result is the game's own shading with an edge
//   fade. Patched copies are cached per original shader (kept alive with a
//   reference, so a pointer is never reused). A shader that cannot be patched
//   (no free register, shader model 1, fixed function) draws as before. The
//   draw-time work is called from lighting.cpp's DrawPrimitive /
//   DrawIndexedPrimitive hooks (Atmosphere_BeforeDraw / AfterDraw), which
//   restore every constant, texture and sampler state they touch.
//
// FOG ON TRANSPARENT DRAWS ([Atmosphere] FogTransparent, default 1, no page box)
//   The sky haze, height fog and shafts are full-screen passes at 0x4F9138,
//   before the transparent half of the frame, so a see-through unit (a
//   CreatureDisplayInfo opacity under 255, a ghost), a spell model or a
//   particle drawn later kept its full colour inside the haze. Every draw
//   inside the M2 scene's transparent passes (0x823CB0 passes 1 and 2, call
//   sites below) now runs with the soft-particle vertex patch (its clip
//   position) and a pixel shader with fogtail_shaders.hlsl spliced onto its
//   end: the same three effects worked out for the fragment's own distance as
//   colour * T + S, mixed per blend state (alpha / premultiplied / solid take
//   the air's colour, additive only dims, modulate eases toward neutral). Its
//   constants are this frame's (MakeTailConstants; the sky's come from
//   Sky_HazeConstants); the shafts read PS_Volume's half-size target. Shader
//   model 3 only; particles in those passes get the fade and the fog in one
//   shader. The ground mist is left out (it lies within the fog's 20 yd start).
//
// WOW.EXE 3.3.5a 12340 ADDRESSES (read statically 2026-12-19)
//   0x007ECEF0  `mov eax, 0xD38B00; ret`: the world light block. The fog the
//               world draws with is at +0x8C colour (D3DCOLOR), +0x90 start,
//               +0x94 end (yards): 0x781610, called from the world update at
//               0x79AC2B, hands exactly those to gx render states 10 / 8 / 9
//               (fog colour / start / end; the D3D backend 0x6A4C30 sends them
//               as D3DRS_FOGCOLOR / FOGSTART / FOGEND, and the shader-model-3
//               shaders get the colour as pixel constant c2: lerp(c2, colour,
//               fog)). 0x7F17xx..0x7F1Axx compute them (under water too).
//               +0xD4 / +0xD8 are the ambient / direct colours lighting.cpp reads.
//   0x004F9138  lighting.cpp's frame hook (`call 0x780640` originally): we
//               chain onto whatever the site calls now (lighting's thunk, or
//               the original), run it first, then our pass.
//   0x00821556  `call 0x821100`: the M2 scene's particle-batch pass (thiscall,
//               4 stack args, returns a count). 0x821100 draws batched particles
//               itself and the rest through 0x821040 (effect M2Scene+0xA0
//               "Particle" or +0xA4 "Particle_Unlit", then CParticleEmitter2
//               draw 0x97A580).
//   0x00823AAD  `call 0x820F40`: the ribbon pass (thiscall, no stack args;
//               effect +0xA4, draw 0x980B70).
//               Both sites are re-pointed to thunks that count us inside a
//               particle pass around the original call.
//   [0xC5DF88]  CGxDevice (+0x397C device, +0xF80 depth range, +0xF88
//               projection, +0x1AF8 / +0x1B00 view stack): as lighting.cpp.
//   0x004F916B / 0x004F91A6 / 0x004F91B9  `call 0x823CB0`: the M2 scene's
//               transparent passes (thiscall(scene, pass 2 / 1), ret 4; pass 0,
//               the solid world, is 0x4F911D before the frame hook). Re-pointed
//               to TransparentThunk, which counts us inside them.
//   0x004F9175  `call 0x77F030` in the world orchestrator: `mov ecx, [0xCD7544];
//               jmp 0x78CA50`, the weather render (after the liquid). Re-pointed
//               to WeatherThunk: the original, then our rain / snow. (The
//               under-water order calls it from 0x4F91AB, left alone.)
//   0x00CD7544  the weather object: +0x08 the current intensity 0..1 (eased
//               toward +0x00 by its update 0x784870), +0x20 the type (Weather.dbc
//               EffectType: 1 rain, 2 snow, 3 sand), set by 0x7846A0 from the
//               SMSG_WEATHER handler 0x526A70.
//   0x00CD8F5C  camera position; 0x004D3790 / 0x004D4DB0 / 0x0071B7F0 the
//               player's outdoors test (as lighting.cpp).

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "atmosphere.h"
#include "atmosphere_shaders.h"
#include "lighting.h"
#include "sky.h"
#include "framecheck.h"

// ------------------------------------------------------------------ client ABI
static const DWORD kSiteFrame        = 0x004F9138;
static const DWORD kFrameStock       = 0x00780640;
static const DWORD kSiteBatch        = 0x00821556;
static const DWORD kBatchFn          = 0x00821100;
static const BYTE  kBatchSig[]       = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x7C, 0x8B, 0x45, 0x10 };
static const DWORD kSiteWeather      = 0x004F9175;
static const DWORD kWeatherFn        = 0x0077F030;
static const BYTE  kWeatherSig[]     = { 0x8B, 0x0D, 0x44, 0x75, 0xCD, 0x00, 0xE9 };
#define kWeatherPtr  0x00CD7544
static const DWORD kSiteRibbon       = 0x00823AAD;
static const DWORD kRibbonFn         = 0x00820F40;
static const BYTE  kRibbonSig[]      = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C, 0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x50 };
// the M2 scene's draw of one pass (thiscall(scene, pass), ret 4): pass 0 is the
// solid world (0x4F911D, before our frame hook), passes 2 and 1 the transparent
// half, after it: above water 2 (0x4F916B) / liquid / weather / 1 (0x4F91B9),
// under water 1 (0x4F91A6) / weather / liquid / 2 (0x4F91B9).
static const DWORD kSceneDrawFn      = 0x00823CB0;
static const BYTE  kSceneDrawSig[]   = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0xBC, 0x00, 0x00, 0x00, 0x56, 0x57 };
static const DWORD kSiteTransparent[3] = { 0x004F916B, 0x004F91A6, 0x004F91B9 };
static const DWORD kLightBlockFn     = 0x007ECEF0;
static const BYTE  kLightBlockSig[]  = { 0xB8, 0x00, 0x8B, 0xD3, 0x00, 0xC3 };
#define kFogColor  (*(const DWORD*)0x00D38B8C)
#define kFogStart  (*(const float*)0x00D38B90)
#define kFogEnd    (*(const float*)0x00D38B94)
#define kCameraPos ((const float*)0x00CD8F5C)

static const DWORD kGetActiveGuid      = 0x004D3790;
static const BYTE  kGetActiveGuidSig[] = { 0x64, 0x8B, 0x0D, 0x2C, 0x00, 0x00, 0x00, 0xA1 };
static const DWORD kObjectPtr          = 0x004D4DB0;
static const BYTE  kObjectPtrSig[]     = { 0x55, 0x8B, 0xEC, 0x64, 0x8B, 0x0D, 0x2C };
static const DWORD kUnitOutdoors       = 0x0071B7F0;
static const BYTE  kUnitOutdoorsSig[]  = { 0x8B, 0x89, 0xB8, 0x00, 0x00, 0x00, 0x51, 0xE8 };
static const DWORD kTypeMaskPlayer     = 0x10;
typedef UINT64 (__cdecl*    GetActiveGuid_t)();
typedef void*  (__cdecl*    ObjectPtr_t)(DWORD lo, DWORD hi, DWORD mask, const char* file, int line);
typedef bool   (__fastcall* UnitOutdoors_t)(void* unit, void* unused);

static const DWORD kCVarLookup       = 0x00767460;
static const BYTE  kCVarLookupSig[]  = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x85, 0xC0 };
static const int   kCVarValue        = 0x28;
static const char  kCVarName[]       = "centurionGraphics";
typedef void* (__cdecl* CVarLookup_t)(const char* name);

#define kGxDevice      (*(BYTE**)0x00C5DF88)
static const DWORD kGx_D3DDevice   = 0x397C;
static const DWORD kGx_DepthRange  = 0xF80;
static const DWORD kGx_Projection  = 0xF88;
static const DWORD kGx_ViewIndex   = 0x1AF8;
static const DWORD kGx_ViewBase    = 0x1B00;
static const DWORD kGx_ViewStride  = 64;
static const DWORD kGx_ViewDepth   = 64;
#define kViewGlobal    ((const float*)0x00ADF5E8)
#define kProjGlobal    ((const float*)0x00ADF628)
#define kWorldFrame    (*(BYTE**)0x00B7436C)
static const DWORD kWf_FarClip     = 0xB14;
static const int   kVtReset        = 16;
static const D3DFORMAT kIntz       = (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z');
static const GUID kIidTexture = { 0x85c31227, 0x3de5, 0x4f00, { 0x9b, 0x3a, 0xf1, 0x1a, 0xc3, 0x8c, 0x18, 0xb5 } };
typedef HRESULT (__stdcall* Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

// ------------------------------------------------------------------ settings
static int   g_hooks       = 1;
static int   g_enabled     = 0;        // [Lighting] Enabled until the CVar is there
static int   g_fog         = 1;        // [Atmosphere] HeightFog
static int   g_soft        = 1;        // [Atmosphere] SoftParticles
static int   g_fogTrans    = 1;        // [Atmosphere] FogTransparent: the haze on see-through models / particles
static int   g_volOn       = 1;        // [Atmosphere] Volumetrics
static float g_volStrength = 1.0f;     // [Atmosphere] VolumetricStrength (the page's slider)
static float g_volDensity  = 0.012f;   // per yard at the fog's base height
static float g_volFalloff  = 30.0f;    // yards for it to thin toward its floor
static float g_volFloor    = 0.25f;    // of the density left high up
static float g_volDistance = 150.0f;   // the march ends here
static float g_volAniso    = 0.6f;     // how tightly the sun's glow sits around the sun
static float g_volPhase    = 0.12f;    // the sun term's gain
static float g_volGlow     = 0.035f;   // the point lights' gain
static float g_fogDensity  = 0.003f;   // per yard, at the fog's base height
static float g_fogFalloff  = 20.0f;    // yards for the density to fall to 1/e
static float g_fogStart    = 20.0f;    // no height fog this close (yards)
static float g_fogMax      = 0.6f;     // most it ever covers
static float g_fogBelow    = 6.0f;     // base height: this far under the camera
static float g_fogRise     = 3.0f;     // how fast the base climbs after the camera (yd/s)
static float g_softRange   = 1.2f;     // a particle is fully faded where it meets geometry, opaque this far in front
static int   g_mist         = 1;       // [Atmosphere] GroundMist
static float g_mistStrength = 1.0f;    // [Atmosphere] GroundMistStrength (the page's slider)
static float g_mistDensity  = 0.06f;   // per yard at the player's feet
static float g_mistHeight   = 1.2f;    // yards for the density to fall to 1/e
static float g_mistReach    = 45.0f;   // gone this far from the player (yards)
static float g_mistMax      = 0.5f;    // most it ever covers (at strength 1)
static char  g_dir[MAX_PATH];
static char  g_ini[MAX_PATH];
static FILETIME g_iniTime;

// ------------------------------------------------------------------ state
static bool  g_installed = false;
static bool  g_failed    = false;
static bool  g_active    = false;
static bool  g_cvarOk    = false;
static bool  g_outdoorOk = false;
static bool  g_partOk    = false;      // the particle call sites are ours
static DWORD g_nextPoll  = 0, g_nextIni = 0;
static DWORD g_frameNext = 0;          // what 0x4F9138 called before us
static DWORD g_batchOrig = kBatchFn, g_ribbonOrig = kRibbonFn;
static int   g_inParticles = 0;        // inside the game's particle / ribbon passes
static int   g_inTransparent = 0;      // inside the M2 scene's transparent passes (1, 2)
static bool  g_transOk = false;        // those call sites are ours
// the fog tail's constants c0..c20 for this frame (fogtail_shaders.hlsl); c17
// (shaft uv) and c19 / c20 (blend) are filled per draw
static float g_tailC[21][4];
static DWORD g_tailFrame = 0xFFFFFFFF; // the frame they were made for
static DWORD g_volFrame  = 0xFFFFFFFF; // the frame the shaft texture was drawn
static float g_hazeCopy[19][4];        // sky.cpp's constants of this frame
static DWORD g_frame = 0;
static bool  g_saidNoDepth = false, g_saidRun = false;

static IDirect3DDevice9*            g_dev     = NULL;
static IDirect3DVertexDeclaration9* g_decl    = NULL;
static IDirect3DVertexShader9*      g_vs      = NULL;
static IDirect3DPixelShader9*       g_psDepth = NULL;
static IDirect3DPixelShader9*       g_psFog   = NULL;
static IDirect3DPixelShader9*       g_psMist  = NULL;
static bool  g_mistBad = false;        // the shader could not be made on this device
static float g_lastMistA = 0;          // the mist weight last drawn (for the log)
static float g_mistAnchor = 0.0f;      // the ground the layer lies on: feet z when last on the ground
static bool  g_mistAnchorOk = false;
static float g_mistGround = 1.0f;      // eased: 0 while flying or swimming
static const DWORD kUnit_Pos       = 0x798;          // x, y, z (playercollide.cpp)
static const DWORD kUnit_MoveFlags = 0x788 + 0x44;   // CMovement flags (jumpflip.cpp)
static const DWORD kMoveFalling    = 0x00001000;
static const DWORD kMoveSwimming   = 0x00200000;
static const DWORD kMoveFlying     = 0x02000000;
static IDirect3DTexture9*           g_zTex    = NULL;   // linear view z, R32F (or R16F)
static IDirect3DSurface9*           g_zSurf   = NULL;
static IDirect3DStateBlock9*        g_state   = NULL;

// weather ([Weather])
static int   g_precip        = 1;      // Precipitation (centurionWeather)
static int   g_wetOn         = 1;      // WetSurfaces (centurionWetSurfaces)
static float g_precipDensity = 1.0f;   // Density (the page's slider)
static IDirect3DPixelShader9*       g_psWet      = NULL;
static IDirect3DVertexShader9*      g_vsPrecip   = NULL;
static IDirect3DPixelShader9*       g_psPrecip   = NULL;
static IDirect3DVertexDeclaration9* g_precipDecl = NULL;
static IDirect3DVertexBuffer9*      g_precipVb   = NULL;   // managed: survive Reset
static IDirect3DIndexBuffer9*       g_precipIb   = NULL;
static IDirect3DTexture9*           g_copyTex    = NULL;   // the frame, for PS_Wet
static IDirect3DSurface9*           g_copySurf   = NULL;
static const int kDrops = 12000;       // at Density 2 in the heaviest rain
static bool  g_weatherBad = false;
static DWORD g_weatherOrig = kWeatherFn;
static float g_wet = 0.0f;             // how soaked the world is, 0..1
static DWORD g_wetTick = 0;
static float g_wetAt[2] = {};
static bool  g_saidRain = false;
struct WeatherNow { int type; float intensity; };
static WeatherNow g_weather = { 0, 0.0f };
// what the weather site needs from this frame's pass
struct DropFrame { DWORD frame; D3DVIEWPORT9 vp; float proj[4], w2v[3][4], cam[3], light[3], outdoor; };
static DropFrame g_drop = {};
static IDirect3DPixelShader9*       g_psVol     = NULL;
static IDirect3DPixelShader9*       g_psVolComp = NULL;
static IDirect3DTexture9*           g_volTex    = NULL;   // half size, A16B16G16R16F: light, view z
static IDirect3DSurface9*           g_volSurf   = NULL;
static bool  g_volBad = false;         // no such target or shader on this device
static unsigned g_volFrames = 0;
static UINT  g_zW = 0, g_zH = 0;
static Reset_t g_realReset = NULL;

// the depth copy as the particles see it
static bool  g_zValid = false;         // made this frame (g_zFrame)
static DWORD g_zFrame = 0;

// the fog's base height
static bool  g_baseInit = false;
static float g_base = 0.0f, g_lastCam[3];
static DWORD g_lastTick = 0;
static float g_outdoor = 1.0f;

// soft-particle counters (logged every 3600 frames)
static unsigned g_spDraws = 0, g_spSoft = 0, g_spNoDepth = 0, g_spOpaque = 0, g_spBlend = 0, g_spShader = 0;
// fog on transparent draws (logged with them)
static unsigned g_ftDraws = 0, g_ftFogged = 0, g_ftBlend = 0, g_ftShader = 0, g_ftStale = 0;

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
    int len = _snprintf_s(line, sizeof(line), _TRUNCATE, "[atmosphere pid%lu] %s\r\n", GetCurrentProcessId(), msg);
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

static bool Sig(DWORD at, const BYTE* sig, size_t n, const char* what)
{
    if (Readable((const void*)at, n) && memcmp((const void*)at, sig, n) == 0)
        return true;
    Log("disabled: %s at 0x%08X does not match (another client build?)", what, at);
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

static bool InThisModule(DWORD p)
{
    HMODULE self = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)&InThisModule, &self) || !self)
        return false;
    HMODULE m = NULL;
    return GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              (LPCSTR)p, &m) && m == self;
}

static float IniFloat(const char* key, float def, float lo, float hi)
{
    char buf[32], d[32];
    _snprintf_s(d, sizeof(d), _TRUNCATE, "%g", def);
    GetPrivateProfileStringA("Atmosphere", key, d, buf, sizeof(buf), g_ini);
    float v = (float)atof(buf);
    if (!(v >= lo)) v = lo;
    if (v > hi) v = hi;
    return v;
}

static bool IniTime(FILETIME& out)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(g_ini, GetFileExInfoStandard, &a)) return false;
    out = a.ftLastWriteTime;
    return true;
}

static void ReadSettings()
{
    g_fog        = GetPrivateProfileIntA("Atmosphere", "HeightFog", 1, g_ini) != 0;
    g_soft       = GetPrivateProfileIntA("Atmosphere", "SoftParticles", 1, g_ini) != 0;
    g_fogTrans   = GetPrivateProfileIntA("Atmosphere", "FogTransparent", 1, g_ini) != 0;
    g_fogDensity = IniFloat("FogDensity", 0.003f, 0.0f, 0.2f);
    g_fogFalloff = IniFloat("FogFalloff", 20.0f, 1.0f, 500.0f);
    g_fogStart   = IniFloat("FogStart", 20.0f, 0.0f, 500.0f);
    g_fogMax     = IniFloat("FogMax", 0.6f, 0.0f, 1.0f);
    g_fogBelow   = IniFloat("FogBelow", 6.0f, -200.0f, 200.0f);
    g_fogRise    = IniFloat("FogRise", 3.0f, 0.0f, 1000.0f);
    g_softRange  = IniFloat("SoftRange", 1.2f, 0.05f, 20.0f);
    g_mist         = GetPrivateProfileIntA("Atmosphere", "GroundMist", 1, g_ini) != 0;
    g_mistStrength = IniFloat("GroundMistStrength", 1.0f, 0.0f, 2.0f);
    g_mistDensity  = IniFloat("MistDensity", 0.06f, 0.0f, 1.0f);
    g_mistHeight   = IniFloat("MistHeight", 1.2f, 0.2f, 10.0f);
    g_mistReach    = IniFloat("MistReach", 45.0f, 5.0f, 200.0f);
    g_mistMax      = IniFloat("MistMax", 0.5f, 0.0f, 1.0f);
    g_volOn       = GetPrivateProfileIntA("Atmosphere", "Volumetrics", 1, g_ini) != 0;
    g_volStrength = IniFloat("VolumetricStrength", 2.0f, 0.0f, 2.0f);
    g_volDensity  = IniFloat("VolumetricDensity", 0.012f, 0.0f, 0.2f);
    g_volFalloff  = IniFloat("VolumetricFalloff", 30.0f, 1.0f, 500.0f);
    g_volFloor    = IniFloat("VolumetricFloor", 0.25f, 0.0f, 1.0f);
    g_volDistance = IniFloat("VolumetricDistance", 150.0f, 10.0f, 500.0f);
    g_volAniso    = IniFloat("VolumetricAnisotropy", 0.6f, 0.0f, 0.95f);
    g_volPhase    = IniFloat("VolumetricSun", 0.12f, 0.0f, 2.0f);
    g_volGlow     = IniFloat("VolumetricGlow", 0.035f, 0.0f, 1.0f);
    g_precip      = GetPrivateProfileIntA("Weather", "Precipitation", 1, g_ini) != 0;
    g_wetOn       = GetPrivateProfileIntA("Weather", "WetSurfaces", 1, g_ini) != 0;
    char density[32];
    GetPrivateProfileStringA("Weather", "Density", "2.0", density, sizeof(density), g_ini);
    g_precipDensity = (float)atof(density);
    if (!(g_precipDensity >= 0.0f)) g_precipDensity = 0.0f;
    if (g_precipDensity > 2.0f) g_precipDensity = 2.0f;
}

void Atmosphere_LoadSettings(const char* dir)
{
    strcpy_s(g_dir, sizeof(g_dir), dir ? dir : "");
    _snprintf_s(g_ini, sizeof(g_ini), _TRUNCATE, "%sAnimSpeedFix.ini", g_dir);
    g_hooks   = GetPrivateProfileIntA("Atmosphere", "Hooks", 1, g_ini);
    g_enabled = GetPrivateProfileIntA("Lighting", "Enabled", 1, g_ini);
    g_active  = g_enabled != 0;
    ReadSettings();
    IniTime(g_iniTime);
}

// ===================================================== shader byte-code patching
// Shader model 2 / 3 token streams (d3d9types.h): an instruction token holds the
// opcode in bits 0-15 and its length in bits 24-27; register tokens hold the
// type in bits 28-30 + 11-12 and the number in bits 0-10.
enum {
    kRegTemp = 0, kRegInput = 1, kRegConst = 2, kRegTexture = 3, kRegRastOut = 4, kRegOutput = 6,
    kRegColorOut = 8, kRegSampler = 10,
};
enum { kOpMov = 1, kOpAdd = 2, kOpMad = 4, kOpMul = 5, kOpRcp = 6, kOpDcl = 0x1F, kOpTexld = 0x42,
       kOpDef = 0x51, kOpDefI = 0x30, kOpDefB = 0x2F };
static const DWORD kTexcoordUsage = 5, kPosUsage = 0, kSoftTexcoord = 15, kSoftT = 7;

static int  RegType(DWORD t) { return (int)(((t >> 28) & 7) | ((t >> 8) & 0x18)); }
static int  RegNum(DWORD t)  { return (int)(t & 0x7FF); }
static DWORD TypeBits(int type) { return ((DWORD)(type & 7) << 28) | ((DWORD)((type >> 3) & 3) << 11); }
static DWORD Dst(int type, int num, DWORD mask = 0xF, bool sat = false)
{
    return 0x80000000 | TypeBits(type) | (mask << 16) | (sat ? 0x00100000u : 0) | (DWORD)num;
}
static DWORD Src(int type, int num, DWORD swz = 0xE4, bool neg = false)
{
    return 0x80000000 | TypeBits(type) | (swz << 16) | (neg ? 0x01000000u : 0) | (DWORD)num;
}
static DWORD Ins(int op, int len) { return (DWORD)op | ((DWORD)len << 24); }
static const DWORD kSwzX = 0x00, kSwzZ = 0xAA, kSwzW = 0xFF;

static bool NoDest(DWORD op)
{
    switch (op) {
    case 0x41: /* texkill */ case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D:
    case 0x1B: case 0x1D: case 0x26: case 0x27: case 0x19: case 0x1A: case 0x1C: case 0x1E: case 0x60:
    case 0x00: /* nop */
        return true;
    }
    return false;
}

struct ShaderScan {
    int major;
    bool vertex;
    int maxTemp;
    BYTE constUsed[256];
    WORD samplers;              // dcl'd samplers
    DWORD inputs;               // ps: dcl'd t (sm2) / v (sm3) registers
    DWORD outputs;              // vs_3_0: dcl'd o registers; vs_2_0: written oT registers
    int posOut;                 // vs_3_0: the o register declared position
    bool softSemantic;          // texcoord15 already used (sm3)
    bool relOut, relConst;
    UINT endAt;                 // index of the end token
};

static bool Scan(const DWORD* code, UINT words, bool vertex, ShaderScan& s)
{
    memset(&s, 0, sizeof(s));
    s.vertex = vertex;
    s.maxTemp = -1;
    s.posOut = -1;
    if (words < 2) return false;
    DWORD ver = code[0];
    if ((ver >> 16) != (vertex ? 0xFFFEu : 0xFFFFu)) return false;
    s.major = (int)((ver >> 8) & 0xFF);
    if (s.major != 2 && s.major != 3) return false;
    for (UINT i = 1; i < words;) {
        DWORD t = code[i];
        DWORD op = t & 0xFFFF;
        if (op == 0xFFFF) { s.endAt = i; return true; }
        if (op == 0xFFFE) { i += 1 + ((t >> 16) & 0x7FFF); continue; }
        UINT n = (t >> 24) & 0xF;
        if (i + 1 + n > words) return false;
        const DWORD* a = code + i + 1;
        if (op == kOpDcl && n == 2) {
            int rt = RegType(a[1]), rn = RegNum(a[1]);
            DWORD usage = a[0] & 0x1F, uidx = (a[0] >> 16) & 0xF;
            if (rt == kRegSampler && rn < 16) s.samplers |= (WORD)(1u << rn);
            if (!vertex && (rt == kRegTexture || rt == kRegInput) && rn < 32) s.inputs |= 1u << rn;
            if (vertex && s.major == 3 && rt == kRegOutput && rn < 32) {
                s.outputs |= 1u << rn;
                if (usage == kPosUsage && uidx == 0) s.posOut = rn;
            }
            if (s.major == 3 && usage == kTexcoordUsage && uidx == kSoftTexcoord &&
                (rt == kRegOutput || rt == kRegInput))
                s.softSemantic = true;
        } else if (op == kOpDef || op == kOpDefI || op == kOpDefB) {
            if (n >= 1 && RegType(a[0]) == kRegConst && RegNum(a[0]) < 256) s.constUsed[RegNum(a[0])] = 1;
        } else {
            for (UINT k = 0; k < n; ++k) {
                DWORD r = a[k];
                int rt = RegType(r), rn = RegNum(r);
                bool dest = k == 0 && !NoDest(op);
                if (rt == kRegTemp && rn > s.maxTemp) s.maxTemp = rn;
                if (rt == kRegConst && rn < 256) {
                    s.constUsed[rn] = 1;
                    if (r & 0x2000) s.relConst = true;
                }
                if (dest && vertex && rt == kRegOutput) {
                    if (r & 0x2000) s.relOut = true;
                    if (s.major == 2 && rn < 32) s.outputs |= 1u << rn;
                }
            }
        }
        i += 1 + n;
    }
    return false;                      // no end token
}

// The vertex shader with its clip position also written to the soft texcoord
// (vs_2_0: oT7; vs_3_0: texcoord15 in a free o register). out holds 8 more words.
static bool PatchVs(const DWORD* code, UINT words, DWORD* out, UINT cap, UINT& outWords)
{
    ShaderScan s;
    if (!Scan(code, words, true, s) || s.relOut) return false;
    int T = s.maxTemp + 1;
    if (T >= (s.major == 3 ? 32 : 12)) return false;
    int O = -1;
    if (s.major == 3) {
        if (s.posOut < 0 || s.softSemantic) return false;
        for (int o = 0; o < 12; ++o) if (!(s.outputs & (1u << o))) { O = o; break; }
        if (O < 0) return false;
    } else {
        if (s.outputs & (1u << kSoftT)) return false;
    }
    if (s.endAt + 12 > cap) return false;
    UINT w = 0;
    out[w++] = code[0];
    if (s.major == 3) {                // dcl_texcoord15 oO
        out[w++] = Ins(kOpDcl, 2);
        out[w++] = 0x80000000 | kTexcoordUsage | (kSoftTexcoord << 16);
        out[w++] = Dst(kRegOutput, O);
    }
    bool wrote = false;
    for (UINT i = 1; i < s.endAt;) {
        DWORD t = code[i];
        DWORD op = t & 0xFFFF;
        UINT n = (op == 0xFFFE) ? ((t >> 16) & 0x7FFF) : ((t >> 24) & 0xF);
        out[w++] = t;
        for (UINT k = 0; k < n; ++k) {
            DWORD r = code[i + 1 + k];
            if (k == 0 && op != 0xFFFE && op != kOpDcl && op != kOpDef && op != kOpDefI && op != kOpDefB &&
                !NoDest(op)) {
                int rt = RegType(r), rn = RegNum(r);
                bool pos = s.major == 3 ? (rt == kRegOutput && rn == s.posOut) : (rt == kRegRastOut && rn == 0);
                if (pos) {
                    r = (r & ~(0x70001800u | 0x7FFu)) | TypeBits(kRegTemp) | (DWORD)T;
                    wrote = true;
                }
            }
            out[w++] = r;
        }
        i += 1 + n;
    }
    if (!wrote) return false;
    int posType = s.major == 3 ? kRegOutput : kRegRastOut, posNum = s.major == 3 ? s.posOut : 0;
    out[w++] = Ins(kOpMov, 2); out[w++] = Dst(posType, posNum); out[w++] = Src(kRegTemp, T);
    out[w++] = Ins(kOpMov, 2); out[w++] = Dst(kRegOutput, s.major == 3 ? O : kSoftT); out[w++] = Src(kRegTemp, T);
    out[w++] = 0x0000FFFF;
    outWords = w;
    return true;
}

// ------------------------------------------------- the fog tail
// fogtail_shaders.hlsl's PS_FogTail, read once: its defs, the registers it
// names, and its instructions, which PatchPs copies onto the end of a game
// pixel shader with every register moved into one the game shader leaves free.
struct TailDef { int reg; DWORD v[4]; };
struct TailInfo {
    bool ok;
    int maxTemp;
    int colIn, clipIn, sampler;        // the tail's v registers (texcoord14 / 15) and its sampler
    BYTE used[256];                    // constants it reads
    BYTE isDef[256];                   // ... of those, the ones it defines itself
    TailDef defs[32];
    int nDefs;
    const DWORD* code;
    UINT bodyAt, endAt;                // its instructions: [bodyAt, endAt), dcl / def / comments skipped
};
static TailInfo g_tail;
static const int kTailConsts = 21;     // c0..c20 are set by us (see fogtail_shaders.hlsl)

static bool FlowOp(DWORD op)
{
    switch (op) {
    case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E:   // call callnz loop ret endloop label
    case 0x26: case 0x27: case 0x28: case 0x29: case 0x2A: case 0x2B:   // rep endrep if ifc else endif
    case 0x2C: case 0x2D: case 0x2E: case 0x41: case 0x5E: case 0x60:   // break breakc mova texkill setp breakp
        return true;
    }
    return false;
}

static bool ParseTail(const DWORD* code, UINT words, TailInfo& t)
{
    memset(&t, 0, sizeof(t));
    t.colIn = t.clipIn = t.sampler = -1;
    t.maxTemp = -1;
    t.code = code;
    if (words < 2 || code[0] != 0xFFFF0300) return false;
    bool body = false;
    for (UINT i = 1; i < words;) {
        DWORD tk = code[i];
        DWORD op = tk & 0xFFFF;
        if (op == 0xFFFF) { t.endAt = i; if (!body) t.bodyAt = i; break; }
        if (op == 0xFFFE) {
            if (body) return false;    // a comment between instructions: not expected
            i += 1 + ((tk >> 16) & 0x7FFF);
            continue;
        }
        UINT n = (tk >> 24) & 0xF;
        if (i + 1 + n > words) return false;
        const DWORD* a = code + i + 1;
        if (op == kOpDcl && n == 2) {
            if (body) return false;
            int rt = RegType(a[1]), rn = RegNum(a[1]);
            DWORD usage = a[0] & 0x1F, uidx = (a[0] >> 16) & 0xF;
            if (rt == kRegSampler) t.sampler = rn;
            else if (rt == kRegInput && usage == kTexcoordUsage && uidx == 14) t.colIn = rn;
            else if (rt == kRegInput && usage == kTexcoordUsage && uidx == 15) t.clipIn = rn;
            else return false;
        } else if (op == kOpDef && n == 5) {
            if (body || t.nDefs >= 32) return false;
            int rn = RegNum(a[0]);
            if (RegType(a[0]) != kRegConst || rn >= 224) return false;
            t.defs[t.nDefs].reg = rn;
            memcpy(t.defs[t.nDefs].v, a + 1, 16);
            ++t.nDefs;
            t.isDef[rn] = 1;
        } else if (op == kOpDefI || op == kOpDefB || FlowOp(op)) {
            return false;
        } else {
            if (!body) { body = true; t.bodyAt = i; }
            for (UINT k = 0; k < n; ++k) {
                DWORD r = a[k];
                if (r & 0x2000) return false;            // relative addressing
                int rt = RegType(r), rn = RegNum(r);
                if (rt == kRegTemp) { if (rn > t.maxTemp) t.maxTemp = rn; }
                else if (rt == kRegConst) { if (rn >= 224) return false; t.used[rn] = 1; }
                else if (rt == kRegInput) { if (rn != t.colIn && rn != t.clipIn) return false; }
                else if (rt == kRegSampler) { if (rn != t.sampler) return false; }
                else if (rt == kRegColorOut) { if (rn != 0) return false; }
                else return false;
            }
        }
        i += 1 + n;
    }
    if (!t.endAt || t.colIn < 0 || t.clipIn < 0 || t.sampler < 0 || t.bodyAt >= t.endAt) return false;
    for (int c = kTailConsts; c < 224; ++c)
        if (t.used[c] && !t.isDef[c]) return false;    // only c0..c20 come from us
    t.ok = true;
    return true;
}

static void LoadTail()
{
    if (g_tail.ok || g_tail.code) return;
    if (!ParseTail((const DWORD*)kAtmosFogTailPS, sizeof(kAtmosFogTailPS) / 4, g_tail)) {
        g_tail.code = (const DWORD*)kAtmosFogTailPS;     // tried: do not parse again
        Log("the fog tail shader could not be read: no fog on transparent draws");
    }
}

struct PsPatch {
    int sampler;                       // where the depth copy goes (soft)
    int k[5];                          // the constants the fade reads (soft)
    int fogSampler;                    // where the shaft texture goes (fog)
    int tk[kTailConsts];               // where the tail's c0..c20 went (-1: not read)
    bool soft, fog;
};

static DWORD Remap(DWORD r, int type, int num)
{
    return (r & ~(0x70001800u | 0x7FFu)) | TypeBits(type) | (DWORD)num;
}

// The pixel shader with its colour output taken into a temp T and then
//   soft: faded by the depth difference:
//     rcp  A.w, P.w            ; P = the clip position the vertex shader passed on
//     mul  A, P, A.w           ; ndc
//     mul  A, A, K0
//     add  A, A, K1            ; -> uv of the depth copy
//     texld B, A, sS           ; scene view z
//     add  B, B.x, -P.w        ; scene - particle (yards)
//     mul_sat B, B, K0.z       ; fade 0..1 over SoftRange
//     mul  B, B, K2
//     add  B, B, K3            ; gain per channel: f * k + (1 - k)
//     add  A, T, -K4           ; colour - neutral
//     mad  T, A, B, K4         ; neutral + (colour - neutral) * gain
//   fog (shader model 3 only): the fog tail, reading T and P, writing oC0;
//   otherwise mov oC0, T.
static bool PatchPs(const DWORD* code, UINT words, DWORD* out, UINT cap, UINT& outWords, PsPatch& p,
                    bool soft = true, bool fog = false)
{
    memset(&p, 0xFF, sizeof(p));
    p.soft = soft; p.fog = fog;
    if (!soft && !fog) return false;
    ShaderScan s;
    if (!Scan(code, words, false, s) || s.relConst) return false;
    if (fog && (s.major != 3 || !g_tail.ok)) return false;
    int temps = s.major == 3 ? 32 : 12;
    int T = s.maxTemp + 1, A = T + 1, B = T + 2, base = T + 3;
    if (B >= temps) return false;
    if (fog && base + g_tail.maxTemp >= temps) return false;
    int P;                             // input register holding the position
    if (s.major == 3) {
        if (s.softSemantic) return false;
        P = -1;
        for (int v = 9; v >= 0; --v) if (!(s.inputs & (1u << v))) { P = v; break; }
    } else {
        P = (s.inputs & (1u << kSoftT)) ? -1 : (int)kSoftT;
    }
    if (P < 0) return false;
    // samplers, highest free first: the depth copy, then the shaft texture
    int k = 15;
    if (soft) {
        while (k >= 0 && (s.samplers & (1u << k))) --k;
        if (k < 0) return false;
        p.sampler = k--;
    }
    if (fog) {
        while (k >= 0 && (s.samplers & (1u << k))) --k;
        if (k < 0) return false;
        p.fogSampler = k;
    }
    // constants, highest free first: the fade's five, then the tail's
    int tailMap[224];
    for (int c = 0; c < 224; ++c) tailMap[c] = -1;
    int c = s.major == 3 ? 223 : 31;
    auto take = [&]() -> int {
        while (c >= 0 && s.constUsed[c]) --c;
        return c >= 0 ? c-- : -1;
    };
    if (soft)
        for (int i = 0; i < 5; ++i) if ((p.k[i] = take()) < 0) return false;
    if (fog)
        for (int tc = 0; tc < 224; ++tc)
            if (g_tail.used[tc] || g_tail.isDef[tc]) {
                if ((tailMap[tc] = take()) < 0) return false;
                if (tc < kTailConsts && !g_tail.isDef[tc]) p.tk[tc] = tailMap[tc];
            }
    UINT tailWords = fog ? (g_tail.endAt - g_tail.bodyAt) + 6 * g_tail.nDefs + 8 : 0;
    if (s.endAt + 56 + tailWords > cap) return false;

    int pType = s.major == 3 ? kRegInput : kRegTexture;
    UINT w = 0;
    out[w++] = code[0];
    if (fog)
        for (int i = 0; i < g_tail.nDefs; ++i) {
            out[w++] = Ins(kOpDef, 5);
            out[w++] = Dst(kRegConst, tailMap[g_tail.defs[i].reg]);
            for (int j = 0; j < 4; ++j) out[w++] = g_tail.defs[i].v[j];
        }
    out[w++] = Ins(kOpDcl, 2);
    out[w++] = s.major == 3 ? (0x80000000 | kTexcoordUsage | (kSoftTexcoord << 16)) : 0x80000000;
    out[w++] = Dst(pType, P);
    if (soft) {
        out[w++] = Ins(kOpDcl, 2);
        out[w++] = 0x90000000;         // 2D
        out[w++] = Dst(kRegSampler, p.sampler);
    }
    if (fog) {
        out[w++] = Ins(kOpDcl, 2);
        out[w++] = 0x90000000;
        out[w++] = Dst(kRegSampler, p.fogSampler);
    }
    bool wrote = false;
    for (UINT i = 1; i < s.endAt;) {
        DWORD t = code[i];
        DWORD op = t & 0xFFFF;
        UINT n = (op == 0xFFFE) ? ((t >> 16) & 0x7FFF) : ((t >> 24) & 0xF);
        out[w++] = t;
        for (UINT k2 = 0; k2 < n; ++k2) {
            DWORD r = code[i + 1 + k2];
            if (k2 == 0 && op != 0xFFFE && op != kOpDcl && op != kOpDef && op != kOpDefI && op != kOpDefB &&
                !NoDest(op) && RegType(r) == kRegColorOut && RegNum(r) == 0) {
                r = Remap(r, kRegTemp, T);
                wrote = true;
            }
            out[w++] = r;
        }
        i += 1 + n;
    }
    if (!wrote) return false;
    if (soft) {
        // one constant register per instruction: the D3D9 runtime refuses two different ones
        const int* K = p.k;
        out[w++] = Ins(kOpRcp, 2);   out[w++] = Dst(kRegTemp, A, 0x8); out[w++] = Src(pType, P, kSwzW);
        out[w++] = Ins(kOpMul, 3);   out[w++] = Dst(kRegTemp, A); out[w++] = Src(pType, P); out[w++] = Src(kRegTemp, A, kSwzW);
        out[w++] = Ins(kOpMul, 3);   out[w++] = Dst(kRegTemp, A); out[w++] = Src(kRegTemp, A); out[w++] = Src(kRegConst, K[0]);
        out[w++] = Ins(kOpAdd, 3);   out[w++] = Dst(kRegTemp, A); out[w++] = Src(kRegTemp, A); out[w++] = Src(kRegConst, K[1]);
        out[w++] = Ins(kOpTexld, 3); out[w++] = Dst(kRegTemp, B); out[w++] = Src(kRegTemp, A);
                                     out[w++] = Src(kRegSampler, p.sampler);
        out[w++] = Ins(kOpAdd, 3);   out[w++] = Dst(kRegTemp, B); out[w++] = Src(kRegTemp, B, kSwzX);
                                     out[w++] = Src(pType, P, kSwzW, true);
        out[w++] = Ins(kOpMul, 3);   out[w++] = Dst(kRegTemp, B, 0xF, true); out[w++] = Src(kRegTemp, B);
                                     out[w++] = Src(kRegConst, K[0], kSwzZ);
        out[w++] = Ins(kOpMul, 3);   out[w++] = Dst(kRegTemp, B); out[w++] = Src(kRegTemp, B); out[w++] = Src(kRegConst, K[2]);
        out[w++] = Ins(kOpAdd, 3);   out[w++] = Dst(kRegTemp, B); out[w++] = Src(kRegTemp, B); out[w++] = Src(kRegConst, K[3]);
        out[w++] = Ins(kOpAdd, 3);   out[w++] = Dst(kRegTemp, A); out[w++] = Src(kRegTemp, T);
                                     out[w++] = Src(kRegConst, K[4], 0xE4, true);
        out[w++] = Ins(kOpMad, 4);   out[w++] = Dst(kRegTemp, T); out[w++] = Src(kRegTemp, A);
                                     out[w++] = Src(kRegTemp, B); out[w++] = Src(kRegConst, K[4]);
    }
    if (fog) {
        for (UINT i = g_tail.bodyAt; i < g_tail.endAt;) {
            DWORD t = g_tail.code[i];
            UINT n = (t >> 24) & 0xF;
            out[w++] = t;
            for (UINT k2 = 0; k2 < n; ++k2) {
                DWORD r = g_tail.code[i + 1 + k2];
                int rt = RegType(r), rn = RegNum(r);
                if (rt == kRegTemp) r = Remap(r, kRegTemp, base + rn);
                else if (rt == kRegConst) r = Remap(r, kRegConst, tailMap[rn]);
                else if (rt == kRegInput && rn == g_tail.colIn) r = Remap(r, kRegTemp, T);
                else if (rt == kRegInput && rn == g_tail.clipIn) r = Remap(r, pType, P);
                else if (rt == kRegSampler) r = Remap(r, kRegSampler, p.fogSampler);
                out[w++] = r;
            }
            i += 1 + n;
        }
    } else {
        out[w++] = Ins(kOpMov, 2);   out[w++] = Dst(kRegColorOut, 0); out[w++] = Src(kRegTemp, T);
    }
    out[w++] = 0x0000FFFF;
    outWords = w;
    return true;
}

// ------------------------------------------------- patched shader cache
struct VsEntry { IDirect3DVertexShader9* orig; IDirect3DVertexShader9* soft; int major; bool ok; };
struct PsEntry { IDirect3DPixelShader9* orig; IDirect3DPixelShader9* soft; PsPatch p; int major; int mode; bool ok; };
enum { kModeSoft = 1, kModeFog = 2 };
static const int kCache = 256;
static VsEntry g_vsCache[kCache];
static PsEntry g_psCache[kCache];
static int g_vsN = 0, g_psN = 0;
static DWORD g_codeBuf[16384], g_outBuf[16384 + 1024];

static void DropCache()
{
    for (int i = 0; i < g_vsN; ++i) {
        if (g_vsCache[i].soft) g_vsCache[i].soft->Release();
        if (g_vsCache[i].orig) g_vsCache[i].orig->Release();
    }
    for (int i = 0; i < g_psN; ++i) {
        if (g_psCache[i].soft) g_psCache[i].soft->Release();
        if (g_psCache[i].orig) g_psCache[i].orig->Release();
    }
    g_vsN = g_psN = 0;
}

static VsEntry* SoftVs(IDirect3DDevice9* dev, IDirect3DVertexShader9* vs)
{
    for (int i = 0; i < g_vsN; ++i) if (g_vsCache[i].orig == vs) return &g_vsCache[i];
    if (g_vsN >= kCache) return NULL;
    VsEntry& e = g_vsCache[g_vsN++];
    e.orig = vs; vs->AddRef();
    e.soft = NULL; e.ok = false; e.major = 0;
    UINT size = 0, words = 0;
    if (SUCCEEDED(vs->GetFunction(NULL, &size)) && size && size <= sizeof(g_codeBuf) &&
        SUCCEEDED(vs->GetFunction(g_codeBuf, &size)) && (e.major = (int)((g_codeBuf[0] >> 8) & 0xFF)) != 0 &&
        PatchVs(g_codeBuf, size / 4, g_outBuf, sizeof(g_outBuf) / 4, words) &&
        SUCCEEDED(dev->CreateVertexShader(g_outBuf, &e.soft)))
        e.ok = true;
    else
        Log("a vertex shader (version 0x%08lX, %u bytes) could not be patched: those draws stay as they are",
            size ? g_codeBuf[0] : 0, size);
    return &e;
}

// The patched copy of ps for this mode (soft, fog or both).
static PsEntry* SoftPs(IDirect3DDevice9* dev, IDirect3DPixelShader9* ps, int mode)
{
    for (int i = 0; i < g_psN; ++i) if (g_psCache[i].orig == ps && g_psCache[i].mode == mode) return &g_psCache[i];
    if (g_psN >= kCache) return NULL;
    PsEntry& e = g_psCache[g_psN++];
    e.orig = ps; ps->AddRef();
    e.soft = NULL; e.ok = false; e.major = 0; e.mode = mode;
    UINT size = 0, words = 0;
    if (SUCCEEDED(ps->GetFunction(NULL, &size)) && size && size <= sizeof(g_codeBuf) &&
        SUCCEEDED(ps->GetFunction(g_codeBuf, &size)) && (e.major = (int)((g_codeBuf[0] >> 8) & 0xFF)) != 0 &&
        PatchPs(g_codeBuf, size / 4, g_outBuf, sizeof(g_outBuf) / 4, words, e.p, (mode & kModeSoft) != 0,
                (mode & kModeFog) != 0) &&
        SUCCEEDED(dev->CreatePixelShader(g_outBuf, &e.soft)))
        e.ok = true;
    else
        Log("a pixel shader (version 0x%08lX, %u bytes) could not be patched for %s: those draws stay as they are",
            size ? g_codeBuf[0] : 0, size,
            mode == kModeSoft ? "soft particles" : mode == kModeFog ? "fog" : "soft particles + fog");
    return &e;
}

// ------------------------------------------------- per draw (lighting.cpp's hooks)
static const int kMaxBorrow = 5 + kTailConsts;
struct Saved {
    IDirect3DVertexShader9* vs;
    IDirect3DPixelShader9* ps;
    int nk, k[kMaxBorrow];
    float c[kMaxBorrow][4];
    int smp[2];                        // borrowed samplers (-1: none)
    IDirect3DBaseTexture9* tex[2];
    DWORD ss[2][6];
};
static Saved g_saved;
static bool  g_inDraw = false;
static const D3DSAMPLERSTATETYPE kSs[6] = { D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER,
                                            D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV, D3DSAMP_SRGBTEXTURE };

// How this blend state fades: gains for colour and alpha, and the colour that
// draws nothing (n). False: a state we do not know how to fade.
static bool FadeFor(IDirect3DDevice9* dev, float& kRgb, float& kA, float& n)
{
    DWORD on = FALSE, src = 0, dst = 0;
    dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &on);
    if (!on) return false;
    dev->GetRenderState(D3DRS_SRCBLEND, &src);
    dev->GetRenderState(D3DRS_DESTBLEND, &dst);
    kRgb = 1; kA = 1; n = 0;
    if (dst == D3DBLEND_ONE) return true;                                       // additive
    if (src == D3DBLEND_SRCALPHA && dst == D3DBLEND_INVSRCALPHA) { kRgb = 0; return true; }   // alpha
    if (src == D3DBLEND_ONE && dst == D3DBLEND_INVSRCALPHA) return true;        // premultiplied
    if ((src == D3DBLEND_DESTCOLOR && dst == D3DBLEND_ZERO) ||
        (src == D3DBLEND_ZERO && dst == D3DBLEND_SRCCOLOR)) { n = 1; kA = 0; return true; }   // modulate
    if (src == D3DBLEND_DESTCOLOR && dst == D3DBLEND_SRCCOLOR) { n = 0.5f; kA = 0; return true; }   // modulate 2x
    return false;
}

// How the fog tail mixes into this blend state (fogtail_shaders.hlsl): the
// colour that draws nothing (n), and how much of the air's own light it lets
// through (k0 + ka * alpha). False: a state we do not know.
static bool FogFor(IDirect3DDevice9* dev, float& n, float& k0, float& ka)
{
    DWORD on = FALSE, src = 0, dst = 0;
    dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &on);
    n = 0; k0 = 1; ka = 0;
    if (!on) return true;                                                       // drawn solid
    dev->GetRenderState(D3DRS_SRCBLEND, &src);
    dev->GetRenderState(D3DRS_DESTBLEND, &dst);
    if (dst == D3DBLEND_ONE) { k0 = 0; return true; }                          // additive: the air is behind it
    if (src == D3DBLEND_SRCALPHA && dst == D3DBLEND_INVSRCALPHA) return true;   // alpha
    if (src == D3DBLEND_ONE && dst == D3DBLEND_ZERO) return true;              // solid
    if (src == D3DBLEND_ONE && dst == D3DBLEND_INVSRCALPHA) { k0 = 0; ka = 1; return true; }   // premultiplied
    if ((src == D3DBLEND_DESTCOLOR && dst == D3DBLEND_ZERO) ||
        (src == D3DBLEND_ZERO && dst == D3DBLEND_SRCCOLOR)) { n = 1; k0 = 0; return true; }   // modulate
    if (src == D3DBLEND_DESTCOLOR && dst == D3DBLEND_SRCCOLOR) { n = 0.5f; k0 = 0; return true; }   // modulate 2x
    return false;
}

static void Borrow(IDirect3DDevice9* dev, int reg, const float* v)
{
    Saved& s = g_saved;
    s.k[s.nk] = reg;
    dev->GetPixelShaderConstantF(reg, s.c[s.nk], 1);
    ++s.nk;
    dev->SetPixelShaderConstantF(reg, v, 1);
}

static void BorrowSampler(IDirect3DDevice9* dev, int slot, int smp, IDirect3DBaseTexture9* tex)
{
    Saved& s = g_saved;
    s.smp[slot] = smp;
    s.tex[slot] = NULL;
    dev->GetTexture(smp, &s.tex[slot]);
    for (int i = 0; i < 6; ++i) dev->GetSamplerState(smp, kSs[i], &s.ss[slot][i]);
    dev->SetTexture(smp, tex);
    dev->SetSamplerState(smp, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(smp, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(smp, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(smp, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(smp, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(smp, D3DSAMP_SRGBTEXTURE, FALSE);
}

// Called before every draw. Inside a particle pass: soft particles. Inside the
// transparent model passes: the fog tail too (particles there get both).
bool Atmosphere_BeforeDraw(IDirect3DDevice9* dev)
{
    if (g_inParticles <= 0 && g_inTransparent <= 0) return false;
    if (g_inDraw || g_failed || !g_active || dev != g_dev) return false;
    bool partPass = g_inParticles > 0 && g_partOk && g_soft;
    bool fogPass = g_inTransparent > 0 && g_transOk && g_fogTrans && g_tail.ok;
    if (!partPass && !fogPass) return false;
    __try {
        float kRgb = 1, kA = 1, n = 0, fn = 0, k0 = 1, ka = 0;
        bool soft = false, fog = false;
        if (partPass) {
            ++g_spDraws;
            if (!g_zValid || g_zFrame != g_frame || !g_zTex) {
                ++g_spNoDepth;
            } else if (FadeFor(dev, kRgb, kA, n)) {
                soft = true;
            } else {
                DWORD on = FALSE;
                dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &on);
                if (on) ++g_spBlend; else ++g_spOpaque;
            }
        }
        if (fogPass) {
            ++g_ftDraws;
            if (g_tailFrame != g_frame) ++g_ftStale;
            else if (FogFor(dev, fn, k0, ka)) fog = true;
            else ++g_ftBlend;
        }
        if (!soft && !fog) return false;
        IDirect3DVertexShader9* vs = NULL;
        IDirect3DPixelShader9* ps = NULL;
        dev->GetVertexShader(&vs);
        dev->GetPixelShader(&ps);
        VsEntry* ve = vs ? SoftVs(dev, vs) : NULL;
        PsEntry* pe = NULL;
        if (ve && ve->ok && ps) {
            int mode = (soft ? kModeSoft : 0) | (fog ? kModeFog : 0);
            pe = SoftPs(dev, ps, mode);
            if ((!pe || !pe->ok) && mode == (kModeSoft | kModeFog)) {   // e.g. shader model 2: soft only
                fog = false;
                pe = SoftPs(dev, ps, kModeSoft);
            }
        }
        // both patched, and of one shader model (3 links by semantic, 2 by oT7 / t7)
        bool match = ve && pe && ve->ok && pe->ok && (ve->major == 3) == (pe->major == 3);
        if (!match) {
            if (vs) vs->Release();
            if (ps) ps->Release();
            if (soft) ++g_spShader;
            if (fog) ++g_ftShader;
            return false;
        }
        Saved& s = g_saved;
        s.vs = vs; s.ps = ps;          // references kept until AfterDraw
        s.nk = 0;
        s.smp[0] = s.smp[1] = -1;

        D3DVIEWPORT9 vp;
        if (FAILED(dev->GetViewport(&vp)) || !vp.Width || !vp.Height) {
            vp.X = vp.Y = 0; vp.Width = g_zW; vp.Height = g_zH;
        }
        if (soft) {
            float tw = (float)g_zW, th = (float)g_zH;
            float k[5][4] = {
                { 0.5f * vp.Width / tw, -0.5f * vp.Height / th, 1.0f / g_softRange, 0 },
                { (vp.X + 0.5f * vp.Width + 0.5f) / tw, (vp.Y + 0.5f * vp.Height + 0.5f) / th, 0, 0 },
                { kRgb, kRgb, kRgb, kA },
                { 1 - kRgb, 1 - kRgb, 1 - kRgb, 1 - kA },
                { n, n, n, 0 },
            };
            for (int i = 0; i < 5; ++i) Borrow(dev, pe->p.k[i], k[i]);
            BorrowSampler(dev, 0, pe->p.sampler, g_zTex);
        }
        if (fog) {
            // the shaft texture: half the depth copy's size, texel t for full pixel 2t
            float lw = 2.0f * ((g_zW + 1) / 2), lh = 2.0f * ((g_zH + 1) / 2);
            float c17[4] = { 0.5f * vp.Width / lw, -0.5f * vp.Height / lh,
                             (vp.X + 0.5f * vp.Width) / lw, (vp.Y + 0.5f * vp.Height) / lh };
            float c19[4] = { fn, fn, fn, 0 }, c20[4] = { k0, ka, 0, 0 };
            for (int i = 0; i < kTailConsts; ++i) {
                int reg = pe->p.tk[i];
                if (reg < 0) continue;
                Borrow(dev, reg, i == 17 ? c17 : i == 19 ? c19 : i == 20 ? c20 : g_tailC[i]);
            }
            bool vol = g_volFrame == g_frame && g_volTex;
            BorrowSampler(dev, 1, pe->p.fogSampler, vol ? (IDirect3DBaseTexture9*)g_volTex : NULL);
            ++g_ftFogged;
        }
        g_inDraw = true;               // our own Set* calls below come back through the hooks
        dev->SetVertexShader(ve->soft);
        dev->SetPixelShader(pe->soft);
        if (soft) ++g_spSoft;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
        g_inDraw = false;
        Log("fault 0x%08lX in a particle / transparent draw: soft particles and height fog off for this session",
            GetExceptionCode());
        return false;
    }
}

void Atmosphere_AfterDraw(IDirect3DDevice9* dev)
{
    if (!g_inDraw) return;
    g_inDraw = false;
    __try {
        Saved& s = g_saved;
        dev->SetVertexShader(s.vs);
        dev->SetPixelShader(s.ps);
        for (int i = s.nk - 1; i >= 0; --i) dev->SetPixelShaderConstantF(s.k[i], s.c[i], 1);
        for (int j = 0; j < 2; ++j) {
            if (s.smp[j] < 0) continue;
            dev->SetTexture(s.smp[j], s.tex[j]);
            for (int i = 0; i < 6; ++i) dev->SetSamplerState(s.smp[j], kSs[i], s.ss[j][i]);
            if (s.tex[j]) s.tex[j]->Release();
        }
        if (s.vs) s.vs->Release();
        if (s.ps) s.ps->Release();
        memset(&s, 0, sizeof(s));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
        Log("fault 0x%08lX restoring after a particle / transparent draw: off for this session", GetExceptionCode());
    }
}

// ------------------------------------------------- particle pass thunks
// 0x821100: thiscall(this, a, b, c, d) -> count, callee pops 16.
static __declspec(naked) void BatchThunk()
{
    __asm {
        inc g_inParticles
        push dword ptr [esp + 16]
        push dword ptr [esp + 16]
        push dword ptr [esp + 16]
        push dword ptr [esp + 16]
        call dword ptr [g_batchOrig]
        dec g_inParticles
        ret 16
    }
}

// 0x820F40: thiscall(this), no stack arguments.
static __declspec(naked) void RibbonThunk()
{
    __asm {
        inc g_inParticles
        call dword ptr [g_ribbonOrig]
        dec g_inParticles
        ret
    }
}

// 0x823CB0: thiscall(scene, pass), ret 4. Every draw inside is transparent
// (passes 1 and 2) and comes after our frame pass: fog them in their shaders.
static DWORD g_sceneOrig = kSceneDrawFn;
static __declspec(naked) void TransparentThunk()
{
    __asm {
        inc g_inTransparent
        push dword ptr [esp + 4]
        call dword ptr [g_sceneOrig]
        dec g_inTransparent
        ret 4
    }
}

// ------------------------------------------------- device objects
static void SafeRelease(IUnknown*& p)
{
    if (p) { p->Release(); p = NULL; }
}
#define RELEASE(p) SafeRelease((IUnknown*&)(p))

static void ReleaseFrameObjects()
{
    RELEASE(g_volSurf);
    RELEASE(g_volTex);
    RELEASE(g_zSurf);
    RELEASE(g_zTex);
    RELEASE(g_state);
    RELEASE(g_copySurf);
    RELEASE(g_copyTex);
    g_zW = g_zH = 0;
    g_zValid = false;
}

static HRESULT __stdcall ResetHook(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
{
    if (dev == g_dev)
        ReleaseFrameObjects();
    return g_realReset(dev, pp);
}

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

static bool EnsureObjects(IDirect3DDevice9* dev, UINT w, UINT h)
{
    if (dev != g_dev) {
        g_zTex = NULL; g_zSurf = NULL; g_state = NULL; g_decl = NULL; g_vs = NULL;
        g_psDepth = NULL; g_psFog = NULL; g_zW = g_zH = 0; g_zValid = false;
        g_psMist = NULL; g_mistBad = false;
        g_psWet = NULL; g_vsPrecip = NULL; g_psPrecip = NULL; g_precipDecl = NULL; g_precipVb = NULL;
        g_precipIb = NULL; g_copyTex = NULL; g_copySurf = NULL; g_weatherBad = false;
        g_psVol = NULL; g_psVolComp = NULL; g_volTex = NULL; g_volSurf = NULL; g_volBad = false;
        g_vsN = g_psN = 0;             // their device is gone
        D3DDEVICE_CREATION_PARAMETERS cp;
        if (SUCCEEDED(dev->GetCreationParameters(&cp)) && (cp.BehaviorFlags & D3DCREATE_PUREDEVICE))
            return false;
        if (!HookReset(dev)) {
            Log("could not hook Reset: off");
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
            FAILED(dev->CreateVertexShader((const DWORD*)kAtmosVS, &g_vs)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kAtmosDepthPS, &g_psDepth)) ||
            FAILED(dev->CreatePixelShader((const DWORD*)kAtmosFogPS, &g_psFog))) {
            Log("creating the shaders failed (needs shader model 3): off");
            RELEASE(g_decl); RELEASE(g_vs); RELEASE(g_psDepth); RELEASE(g_psFog);
            g_failed = true;
            return false;
        }
    }
    if (g_zTex && (g_zW != w || g_zH != h)) {
        RELEASE(g_zSurf); RELEASE(g_zTex); RELEASE(g_volSurf); RELEASE(g_volTex);
    }
    if (!g_zTex) {
        static const D3DFORMAT fmts[2] = { D3DFMT_R32F, D3DFMT_R16F };
        for (int i = 0; i < 2 && !g_zTex; ++i)
            if (SUCCEEDED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, fmts[i], D3DPOOL_DEFAULT, &g_zTex, NULL)) &&
                FAILED(g_zTex->GetSurfaceLevel(0, &g_zSurf)))
                RELEASE(g_zTex);
        if (!g_zTex) {
            Log("no R32F / R16F render target %ux%u: off", w, h);
            g_failed = true;
            return false;
        }
        g_zW = w; g_zH = h;
    }
    if (!g_state && FAILED(dev->CreateStateBlock(D3DSBT_ALL, &g_state)))
        return false;
    return true;
}

// ------------------------------------------------- the frame pass
struct AtmosInputs {
    D3DVIEWPORT9 vp;                   // the world viewport
    float proj[16];                    // the client's GL-style projection (rows)
    float worldZ[4];                   // world height of a view point above the camera: dot(xyz, v)
    float depthA, depthB, farLimit;
    float camZ;                        // camera world height
    DWORD fogColor;
    float fogEnd;
    float outdoor;                     // 0..1
    float v2w[3][4];                   // world.i = dot(row.xyz, view v); w = camera world position
    float light[3];                    // the game's direct light colour
    float wet, rain;                   // how soaked (0..1), rain falling now (0..1)
    float feet[3];                     // the ground mist's centre: the player's x, y and the ground's z
    float mistGround;                  // 0..1: 0 while flying or swimming
    const LightingVolume* vol;         // this frame's sun map and lights (NULL: no volumetrics)
};

static float g_lastFogA = 0;           // the fog weight last drawn (for the log)

static void SetPassStates(IDirect3DDevice9* dev)
{
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->SetVertexDeclaration(g_decl);
    dev->SetVertexShader(g_vs);
}

static void DrawFullScreen(IDirect3DDevice9* dev)
{
    static const float tri[3][4] = { { -1, -1, 0.5f, 1 }, { -1, 3, 0.5f, 1 }, { 3, -1, 0.5f, 1 } };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(tri[0]));
}

// ------------------------------------------------- weather
static bool EnsureWeather(IDirect3DDevice9* dev)
{
    if (g_weatherBad) return false;
    if (g_precipIb) return true;
    static const D3DVERTEXELEMENT9 el[] = {
        { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 }, D3DDECL_END()
    };
    bool ok = SUCCEEDED(dev->CreatePixelShader((const DWORD*)kAtmosWetPS, &g_psWet)) &&
              SUCCEEDED(dev->CreateVertexShader((const DWORD*)kAtmosPrecipVS, &g_vsPrecip)) &&
              SUCCEEDED(dev->CreatePixelShader((const DWORD*)kAtmosPrecipPS, &g_psPrecip)) &&
              SUCCEEDED(dev->CreateVertexDeclaration(el, &g_precipDecl)) &&
              SUCCEEDED(dev->CreateVertexBuffer(kDrops * 4 * 16, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED,
                                                &g_precipVb, NULL)) &&
              SUCCEEDED(dev->CreateIndexBuffer(kDrops * 6 * 2, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED,
                                               &g_precipIb, NULL));
    float* v = NULL;
    WORD* ix = NULL;
    if (ok && SUCCEEDED(g_precipVb->Lock(0, 0, (void**)&v, 0))) {
        unsigned seed = 77u;
        auto rnd = [&seed]() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) * (1.0f / 16777216.0f); };
        for (int i = 0; i < kDrops; ++i) {
            float x = rnd(), y = rnd(), z = rnd();
            for (int k = 0; k < 4; ++k, v += 4) { v[0] = x; v[1] = y; v[2] = z; v[3] = (float)k; }
        }
        g_precipVb->Unlock();
    } else
        ok = false;
    if (ok && SUCCEEDED(g_precipIb->Lock(0, 0, (void**)&ix, 0))) {
        static const WORD quad[6] = { 0, 1, 2, 2, 1, 3 };
        for (int i = 0; i < kDrops; ++i)
            for (int k = 0; k < 6; ++k) *ix++ = (WORD)(i * 4 + quad[k]);
        g_precipIb->Unlock();
    } else
        ok = false;
    if (!ok) {
        RELEASE(g_precipIb); RELEASE(g_precipVb); RELEASE(g_precipDecl);
        RELEASE(g_psWet); RELEASE(g_vsPrecip); RELEASE(g_psPrecip);
        g_weatherBad = true;
        Log("creating the weather shaders or buffers failed: no rain, snow or wet ground of ours");
    }
    return ok;
}

// Wet ground over the frame so far (the depth copy made, the pass states set).
static void RenderWet(IDirect3DDevice9* dev, IDirect3DSurface9* rt, const AtmosInputs& in, float air)
{
    float strength = in.outdoor * air;
    if (!g_wetOn || in.wet <= 0.01f || strength <= 0.01f || !EnsureWeather(dev))
        return;
    D3DSURFACE_DESC d;
    if (FAILED(rt->GetDesc(&d)) || d.Width != g_zW || d.Height != g_zH || d.MultiSampleType != D3DMULTISAMPLE_NONE)
        return;
    if (!g_copyTex &&
        (FAILED(dev->CreateTexture(d.Width, d.Height, 1, D3DUSAGE_RENDERTARGET, d.Format, D3DPOOL_DEFAULT,
                                   &g_copyTex, NULL)) || FAILED(g_copyTex->GetSurfaceLevel(0, &g_copySurf)))) {
        RELEASE(g_copySurf); RELEASE(g_copyTex);
        g_weatherBad = true;
        return;
    }
    dev->SetTexture(1, NULL);
    if (FAILED(dev->StretchRect(rt, NULL, g_copySurf, NULL, D3DTEXF_NONE)))
        return;
    float c[13][4] = {};
    c[0][0] = (float)in.vp.X; c[0][1] = (float)in.vp.Y; c[0][2] = (float)in.vp.Width; c[0][3] = (float)in.vp.Height;
    c[1][0] = 1.0f / g_zW; c[1][1] = 1.0f / g_zH;
    c[2][0] = in.proj[0]; c[2][1] = in.proj[5]; c[2][2] = in.proj[8]; c[2][3] = in.proj[9];
    memcpy(c[7], in.v2w, sizeof(in.v2w));
    c[10][0] = in.wet; c[10][1] = in.rain; c[10][2] = (GetTickCount() % 3600000u) / 1000.0f;
    c[10][3] = strength;
    for (int i = 0; i < 3; ++i) {
        float fog = ((in.fogColor >> (16 - 8 * i)) & 0xFF) / 255.0f;
        float sky = fog * 0.75f + in.light[i] * 0.25f + 0.04f;
        c[11][i] = sky > 1 ? 1 : sky;
        c[12][i] = in.light[i];
    }
    dev->SetPixelShaderConstantF(0, c[0], 13);
    dev->SetRenderTarget(0, rt);
    dev->SetViewport(&in.vp);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                D3DCOLORWRITEENABLE_BLUE);
    dev->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(1, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->SetTexture(0, g_zTex);
    dev->SetTexture(1, g_copyTex);
    dev->SetPixelShader(g_psWet);
    DrawFullScreen(dev);
    dev->SetTexture(1, NULL);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
}

// Our rain streaks / snow flakes into the bound world target. Returns drops drawn.
static int RenderDrops(IDirect3DDevice9* dev, const DropFrame& f, const WeatherNow& w, float seconds)
{
    bool snow = w.type == 2;
    float amount = w.intensity > 1 ? 1 : w.intensity;
    int n = (int)((snow ? 4500.0f : 6000.0f) * g_precipDensity * amount);
    if (n > kDrops) n = kDrops;
    if ((w.type != 1 && w.type != 2) || n < 8 || f.outdoor <= 0.01f || !g_zTex || !g_state || !EnsureWeather(dev))
        return 0;
    g_state->Capture();
    float c[8][4] = {};
    memcpy(c[0], f.w2v, sizeof(f.w2v));
    memcpy(c[3], f.proj, sizeof(f.proj));
    memcpy(c[4], f.cam, sizeof(f.cam));
    c[4][3] = seconds;
    const float box[4]  = { snow ? 30.0f : 36.0f, snow ? 30.0f : 36.0f, snow ? 18.0f : 26.0f, snow ? 1.0f : 0.0f };
    const float vel[4]  = { snow ? 0.5f : 1.6f, snow ? 0.3f : 0.9f, snow ? -1.7f : -22.0f, 1.1f };
    const float size[4] = { snow ? 0.035f : 0.009f, snow ? 0.0016f : 0.00075f, 0, 0 };
    memcpy(c[5], box, 16); memcpy(c[6], vel, 16); memcpy(c[7], size, 16);
    float ps[2][4] = {};
    const float tint[3] = { snow ? 0.92f : 0.66f, snow ? 0.95f : 0.73f, snow ? 1.0f : 0.84f };
    for (int i = 0; i < 3; ++i) {
        float light = 0.35f + 0.65f * f.light[i];
        ps[0][i] = tint[i] * (light > 1 ? 1 : light);
    }
    ps[0][3] = (snow ? 0.8f : 0.42f) * f.outdoor;
    ps[1][0] = 1.0f / g_zW; ps[1][1] = 1.0f / g_zH; ps[1][2] = snow ? 1.0f : 0.0f;

    SetPassStates(dev);
    dev->SetViewport(&f.vp);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                D3DCOLORWRITEENABLE_BLUE);
    dev->SetVertexDeclaration(g_precipDecl);
    dev->SetVertexShader(g_vsPrecip);
    dev->SetPixelShader(g_psPrecip);
    dev->SetVertexShaderConstantF(0, c[0], 8);
    dev->SetPixelShaderConstantF(0, ps[0], 2);
    dev->SetTexture(0, g_zTex);
    dev->SetStreamSource(0, g_precipVb, 0, 16);
    dev->SetIndices(g_precipIb);
    dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, n * 4, 0, n * 2);
    dev->SetTexture(0, NULL);
    g_state->Apply();
    // set the game's shaders again through the device hooks, so their trackers match
    IDirect3DVertexShader9* vs = NULL;
    if (SUCCEEDED(dev->GetVertexShader(&vs))) { dev->SetVertexShader(vs); if (vs) vs->Release(); }
    IDirect3DPixelShader9* cur = NULL;
    if (SUCCEEDED(dev->GetPixelShader(&cur))) { dev->SetPixelShader(cur); if (cur) cur->Release(); }
    return n;
}

// The client's weather as it stands.
static bool ReadWeather(WeatherNow& w)
{
    w.type = 0; w.intensity = 0;
    BYTE* o = Readable((const void*)kWeatherPtr, 4) ? *(BYTE**)kWeatherPtr : NULL;
    if (!o || !Readable(o, 0x24)) return false;
    float i = *(const float*)(o + 0x08);
    int type = *(const int*)(o + 0x20);
    if (!_finite(i) || type < 0 || type > 3) return false;
    w.type = type;
    w.intensity = i < 0 ? 0 : i > 1 ? 1 : i;
    return true;
}

// Rain soaks the world over some 20-60 s and it dries over 70; a long jump of
// the camera (teleport) starts dry.
static void UpdateWetness(const WeatherNow& w, const float* cam, DWORD now)
{
    float dt = g_wetTick ? (now - g_wetTick) / 1000.0f : 0.0f;
    g_wetTick = now;
    if (dt > 1.0f) dt = 1.0f;
    if (fabsf(cam[0] - g_wetAt[0]) + fabsf(cam[1] - g_wetAt[1]) > 300.0f) g_wet = 0.0f;
    g_wetAt[0] = cam[0]; g_wetAt[1] = cam[1];
    if (w.type == 1 && w.intensity > 0.05f) {
        float top = 0.35f + w.intensity;
        if (top > 1.0f) top = 1.0f;
        if (g_wet < top) {
            g_wet += dt * (0.4f + w.intensity) / 25.0f;
            if (g_wet > top) g_wet = top;
        } else
            g_wet = g_wet - dt / 70.0f > top ? g_wet - dt / 70.0f : top;
    } else {
        g_wet -= dt / 70.0f;
        if (g_wet < 0.0f) g_wet = 0.0f;
    }
}

// The fog's base height this frame (follows the camera down at once, up slowly).
static float FogBase(float camZ, const float* cam)
{
    DWORD now = GetTickCount();
    float target = camZ - g_fogBelow;
    bool jumped = g_baseInit && cam &&
                  (fabsf(cam[0] - g_lastCam[0]) + fabsf(cam[1] - g_lastCam[1]) > 100.0f);
    if (!g_baseInit || jumped || target < g_base) {
        g_base = target;
    } else {
        float dt = (now - g_lastTick) / 1000.0f;
        if (dt > 1.0f) dt = 1.0f;
        float up = g_fogRise * dt;
        g_base += (target - g_base < up) ? target - g_base : up;
    }
    g_baseInit = true;
    g_lastTick = now;
    if (cam) memcpy(g_lastCam, cam, sizeof(g_lastCam));
    return g_base;
}

// The volume pass's shaders and half-size target (only when it first runs).
static bool EnsureVolume(IDirect3DDevice9* dev)
{
    if (g_volBad) return false;
    if (!g_psVol && (FAILED(dev->CreatePixelShader((const DWORD*)kAtmosVolumePS, &g_psVol)) ||
                     FAILED(dev->CreatePixelShader((const DWORD*)kAtmosVolCompPS, &g_psVolComp)))) {
        RELEASE(g_psVol); RELEASE(g_psVolComp);
        g_volBad = true;
        Log("the volumetric shaders could not be created: no sun shafts");
        return false;
    }
    if (!g_volTex) {
        if (FAILED(dev->CreateTexture((g_zW + 1) / 2, (g_zH + 1) / 2, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F,
                                      D3DPOOL_DEFAULT, &g_volTex, NULL)) ||
            FAILED(g_volTex->GetSurfaceLevel(0, &g_volSurf))) {
            RELEASE(g_volSurf); RELEASE(g_volTex);
            g_volBad = true;
            Log("no A16B16G16R16F render target: no sun shafts");
            return false;
        }
    }
    return true;
}

// Sun shafts and point-light glow into the half-size target, then over the
// frame. The z copy (g_zTex) is made and the pass states set.
static void RenderVolume(IDirect3DDevice9* dev, IDirect3DSurface9* rt, const AtmosInputs& in, float base,
                         float under)
{
    const LightingVolume& v = *in.vol;
    float sun = v.atlas ? v.sunWeight * under : 0.0f;
    if ((sun <= 0.001f && v.lights <= 0) || g_volStrength <= 0.0f || !EnsureVolume(dev))
        return;
    UINT lw = (g_zW + 1) / 2, lh = (g_zH + 1) / 2;
    float c[52][4] = {};
    c[0][0] = (float)in.vp.X; c[0][1] = (float)in.vp.Y; c[0][2] = (float)in.vp.Width; c[0][3] = (float)in.vp.Height;
    c[1][0] = 1.0f / g_zW; c[1][1] = 1.0f / g_zH;
    c[2][0] = in.proj[0]; c[2][1] = in.proj[5]; c[2][2] = in.proj[8]; c[2][3] = in.proj[9];
    c[4][0] = in.worldZ[0]; c[4][1] = in.worldZ[1]; c[4][2] = in.worldZ[2];
    c[7][0] = g_volDensity; c[7][1] = 1.0f / g_volFalloff; c[7][2] = base - in.camZ; c[7][3] = g_volDistance;
    c[8][0] = sun; c[8][1] = g_volAniso; c[8][2] = g_volFloor; c[8][3] = v.split;
    c[9][0] = v.sunV[0]; c[9][1] = v.sunV[1]; c[9][2] = v.sunV[2]; c[9][3] = g_volGlow;
    c[10][0] = v.sunCol[0]; c[10][1] = v.sunCol[1]; c[10][2] = v.sunCol[2]; c[10][3] = v.distance;
    c[11][0] = v.atlasW > 0 ? 1.0f / v.atlasW : 0; c[11][1] = v.atlasH > 0 ? 1.0f / v.atlasH : 0;
    c[11][2] = v.atlasH; c[11][3] = (float)v.cascades;
    c[12][0] = v.bias[0]; c[12][1] = v.bias[1]; c[12][2] = (float)v.lights; c[12][3] = g_volPhase;
    memcpy(c[13], v.rows, sizeof(v.rows));
    c[19][0] = 1.0f / lw; c[19][1] = 1.0f / lh; c[19][2] = g_volStrength;
    for (int i = 0; i < v.lights && i < 16; ++i) {
        memcpy(c[20 + i], v.light[i].pos, 12);
        c[20 + i][3] = v.light[i].radius;
        memcpy(c[36 + i], v.light[i].col, 12);
    }
    dev->SetPixelShaderConstantF(0, c[0], 52);

    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetTexture(1, NULL);
    dev->SetRenderTarget(0, g_volSurf);
    D3DVIEWPORT9 low = { 0, 0, lw, lh, 0.0f, 1.0f };
    dev->SetViewport(&low);
    dev->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(1, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->SetTexture(0, g_zTex);
    dev->SetTexture(1, v.atlas);
    dev->SetPixelShader(g_psVol);
    DrawFullScreen(dev);

    // screen blend over the frame: light only ever adds, and never past white
    dev->SetTexture(1, NULL);
    dev->SetRenderTarget(0, rt);
    dev->SetViewport(&in.vp);
    dev->SetTexture(1, g_volTex);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_INVDESTCOLOR);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                D3DCOLORWRITEENABLE_BLUE);
    dev->SetPixelShader(g_psVolComp);
    DrawFullScreen(dev);
    ++g_volFrames;
    g_volFrame = g_frame;              // the transparent draws read it too
}

// Where the mist lies: on the ground the player last stood on. A jump keeps it
// down there, a fall takes it down with the player, a teleport or a long move
// starts over; flying and swimming fade it out (eased), so it never hangs in
// the air or lies on the water.
static void MistAnchor(float* feet, DWORD flags, float camZ)
{
    bool air = (flags & (kMoveFlying | kMoveSwimming)) != 0;
    bool falling = (flags & kMoveFalling) != 0;
    float z = feet[2];
    if (!g_mistAnchorOk || !falling || z < g_mistAnchor || g_mistAnchor - z > 60.0f || z - g_mistAnchor > 15.0f ||
        camZ < g_mistAnchor - 30.0f)
        g_mistAnchor = z;
    g_mistAnchorOk = true;
    feet[2] = g_mistAnchor;
    g_mistGround += ((air ? 0.0f : 1.0f) - g_mistGround) * 0.05f;
}

// The ground mist over the frame so far (the depth copy made, the pass states set).
static void RenderMist(IDirect3DDevice9* dev, IDirect3DSurface9* rt, const AtmosInputs& in, float under)
{
    g_lastMistA = 0;
    float weight = under * in.outdoor * in.mistGround;
    if (!g_mist || g_mistStrength <= 0.0f || g_mistDensity <= 0.0f || weight <= 0.001f || g_mistBad)
        return;
    if (!g_psMist && FAILED(dev->CreatePixelShader((const DWORD*)kAtmosMistPS, &g_psMist))) {
        g_psMist = NULL;
        g_mistBad = true;
        Log("the ground mist shader could not be created: no ground mist");
        return;
    }
    g_lastMistA = weight;
    float most = g_mistMax * g_mistStrength;
    float c[11][4] = {};
    c[0][0] = (float)in.vp.X; c[0][1] = (float)in.vp.Y; c[0][2] = (float)in.vp.Width; c[0][3] = (float)in.vp.Height;
    c[1][0] = 1.0f / g_zW; c[1][1] = 1.0f / g_zH;
    c[2][0] = in.proj[0]; c[2][1] = in.proj[5]; c[2][2] = in.proj[8]; c[2][3] = in.proj[9];
    memcpy(c[5], in.v2w, sizeof(in.v2w));
    memcpy(c[8], in.feet, sizeof(in.feet));
    c[8][3] = (GetTickCount() % 3600000u) / 1000.0f;
    c[9][0] = g_mistDensity * g_mistStrength; c[9][1] = 1.0f / g_mistHeight; c[9][2] = g_mistReach;
    c[9][3] = most > 0.9f ? 0.9f : most;
    for (int i = 0; i < 3; ++i) {
        float fog = ((in.fogColor >> (16 - 8 * i)) & 0xFF) / 255.0f;
        float col = fog * 0.6f + in.light[i] * 0.3f + 0.03f;
        c[10][i] = col > 1 ? 1 : col;
    }
    c[10][3] = weight;
    dev->SetPixelShaderConstantF(0, c[0], 11);
    dev->SetRenderTarget(0, rt);
    dev->SetViewport(&in.vp);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                D3DCOLORWRITEENABLE_BLUE);
    dev->SetTexture(0, g_zTex);
    dev->SetPixelShader(g_psMist);
    DrawFullScreen(dev);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
}

// Depth copy (always, for the particles) and the fog (when on). The caller has
// checked the depth is INTZ. Returns false if the pass objects could not be made.
static bool RenderAtmosphere(IDirect3DDevice9* dev, IDirect3DSurface9* depth, IDirect3DTexture9* depthTex,
                             const D3DSURFACE_DESC& dd, IDirect3DSurface9* rt, const AtmosInputs& in,
                             bool fog, float base)
{
    if (!EnsureObjects(dev, dd.Width, dd.Height))
        return false;
    g_state->Capture();
    SetPassStates(dev);
    dev->SetDepthStencilSurface(NULL);           // never sample the bound depth buffer

    // the depth copy
    dev->SetRenderTarget(0, g_zSurf);
    D3DVIEWPORT9 full = { 0, 0, dd.Width, dd.Height, 0.0f, 1.0f };
    dev->SetViewport(&full);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    float c[7][4] = {
        { (float)in.vp.X, (float)in.vp.Y, (float)in.vp.Width, (float)in.vp.Height },
        { 1.0f / dd.Width, 1.0f / dd.Height, 0, 0 },
        { in.proj[0], in.proj[5], in.proj[8], in.proj[9] },
        { in.depthA, in.depthB, in.farLimit, 0 },
        { in.worldZ[0], in.worldZ[1], in.worldZ[2], 0 },
        { 0, 0, 0, 0 },
        { 0, 0, 0, 0 },
    };
    dev->SetPixelShaderConstantF(0, c[0], 7);
    dev->SetTexture(0, depthTex);
    dev->SetPixelShader(g_psDepth);
    DrawFullScreen(dev);

    // thick close fog (under water): none of our fog or shafts
    float under = (in.fogEnd - 60.0f) / 80.0f;
    under = under < 0 ? 0 : under > 1 ? 1 : under;

    // wet ground, under the fog
    RenderWet(dev, rt, in, under);

    // the height fog
    g_lastFogA = 0;
    if (fog) {
        float h0 = in.camZ - base;
        float dc = g_fogDensity * expf(-h0 / g_fogFalloff);
        if (dc > 1.0f) dc = 1.0f;
        float weight = under * in.outdoor;
        g_lastFogA = weight;
        if (weight > 0.001f && dc > 0.0f) {
            c[1][0] = 1.0f / g_zW; c[1][1] = 1.0f / g_zH;
            c[5][0] = dc; c[5][1] = 1.0f / g_fogFalloff; c[5][2] = g_fogStart; c[5][3] = g_fogMax;
            c[6][0] = ((in.fogColor >> 16) & 0xFF) / 255.0f;
            c[6][1] = ((in.fogColor >> 8) & 0xFF) / 255.0f;
            c[6][2] = (in.fogColor & 0xFF) / 255.0f;
            c[6][3] = weight;
            dev->SetPixelShaderConstantF(0, c[0], 7);
            dev->SetRenderTarget(0, rt);
            dev->SetViewport(&in.vp);
            dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
            dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            dev->SetTexture(0, g_zTex);
            dev->SetPixelShader(g_psFog);
            DrawFullScreen(dev);
        }
    }

    // the ground mist, on top of the height fog
    RenderMist(dev, rt, in, under);

    if (in.vol)
        RenderVolume(dev, rt, in, base, under);

    dev->SetTexture(0, NULL);
    dev->SetTexture(1, NULL);
    dev->SetRenderTarget(0, rt);       // (resets the viewport; the state block puts it back)
    dev->SetDepthStencilSurface(depth);
    g_state->Apply();
    // set the game's shaders again through the device hooks, so their trackers match
    IDirect3DVertexShader9* vs = NULL;
    if (SUCCEEDED(dev->GetVertexShader(&vs))) { dev->SetVertexShader(vs); if (vs) vs->Release(); }
    IDirect3DPixelShader9* ps = NULL;
    if (SUCCEEDED(dev->GetPixelShader(&ps))) { dev->SetPixelShader(ps); if (ps) ps->Release(); }
    g_zValid = true;
    g_zFrame = g_frame;
    return true;
}

static bool Finite(const float* v, int n)
{
    for (int i = 0; i < n; ++i)
        if (!_finite(v[i])) return false;
    return true;
}

static bool IsPerspective(const float* p)
{
    return Finite(p, 16) && fabsf(p[11] - 1.0f) < 1e-3f && fabsf(p[15]) < 1e-3f &&
           fabsf(p[0]) > 1e-4f && fabsf(p[5]) > 1e-4f;
}

static bool ReadMatrices(BYTE* gx, float* view, float* proj)
{
    DWORD index = *(DWORD*)(gx + kGx_ViewIndex);
    if (index < kGx_ViewDepth) {
        memcpy(view, gx + kGx_ViewBase + index * kGx_ViewStride, 64);
        memcpy(proj, gx + kGx_Projection, 64);
        if (Finite(view, 16) && IsPerspective(proj))
            return true;
    }
    memcpy(view, kViewGlobal, 64);
    memcpy(proj, kProjGlobal, 64);
    return Finite(view, 16) && IsPerspective(proj);
}

// The player's outdoors flag, and (when pos is given and the read works) the
// player's world position (unit +0x798) and movement flags (CMovement +0x44).
static bool PlayerOutdoors(bool& outdoors, float* pos = NULL, bool* hasPos = NULL, DWORD* moveFlags = NULL)
{
    outdoors = true;
    if (hasPos) *hasPos = false;
    if (moveFlags) *moveFlags = 0;
    if (!g_outdoorOk) return false;
    __try {
        UINT64 guid = ((GetActiveGuid_t)kGetActiveGuid)();
        if (!guid) return false;
        void* unit = ((ObjectPtr_t)kObjectPtr)((DWORD)guid, (DWORD)(guid >> 32), kTypeMaskPlayer,
                                                __FILE__, __LINE__);
        if (!unit) return false;
        outdoors = ((UnitOutdoors_t)kUnitOutdoors)(unit, NULL);
        if (pos && hasPos && Readable((BYTE*)unit + kUnit_Pos, 12)) {
            memcpy(pos, (BYTE*)unit + kUnit_Pos, 12);
            *hasPos = Finite(pos, 3);
        }
        if (moveFlags && Readable((BYTE*)unit + kUnit_MoveFlags, 4))
            *moveFlags = *(const DWORD*)((BYTE*)unit + kUnit_MoveFlags);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void Poll()
{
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
                    Log("%s = %s: height fog / soft particles %s", kCVarName, v, on ? "on" : "off");
                    if (!on) ReleaseFrameObjects();
                }
            }
        }
    }
    if ((int)(now - g_nextIni) >= 0) {
        g_nextIni = now + 1000;
        FILETIME t;
        if (IniTime(t) && CompareFileTime(&t, &g_iniTime) != 0) {
            g_iniTime = t;
            int fog = g_fog, soft = g_soft, vol = g_volOn, precip = g_precip, wetOn = g_wetOn, mist = g_mist;
            ReadSettings();
            if (fog != g_fog || soft != g_soft || vol != g_volOn || precip != g_precip || wetOn != g_wetOn ||
                mist != g_mist)
                Log("ini changed: HeightFog %d, SoftParticles %d, Volumetrics %d, Precipitation %d, WetSurfaces %d, "
                    "GroundMist %d", g_fog, g_soft, g_volOn, g_precip, g_wetOn, g_mist);
            if (!g_fog && !g_soft && !g_volOn && !g_precip && !g_wetOn && !g_mist) ReleaseFrameObjects();
        }
    }
}

// The fog tail's constants for this frame (fogtail_shaders.hlsl c0..c20), the
// same numbers the frame's own sky haze, height fog and shafts were drawn with.
static void MakeTailConstants(const AtmosInputs& in, float base, bool haze)
{
    float (*c)[4] = g_tailC;
    memset(g_tailC, 0, sizeof(g_tailC));
    c[0][0] = in.proj[0]; c[0][1] = in.proj[5]; c[0][2] = in.proj[8]; c[0][3] = in.proj[9];
    c[1][0] = in.worldZ[0]; c[1][1] = in.worldZ[1]; c[1][2] = in.worldZ[2];
    // the height fog, as RenderAtmosphere drew it (weight 0 when it did not)
    float under = (in.fogEnd - 60.0f) / 80.0f;
    under = under < 0 ? 0 : under > 1 ? 1 : under;
    float dc = g_fogDensity * expf(-(in.camZ - base) / g_fogFalloff);
    if (dc > 1.0f) dc = 1.0f;
    float weight = g_fog ? under * in.outdoor : 0.0f;
    if (!(weight > 0.001f && dc > 0.0f)) weight = 0.0f;
    c[2][0] = dc; c[2][1] = 1.0f / g_fogFalloff; c[2][2] = g_fogStart; c[2][3] = g_fogMax;
    c[3][0] = ((in.fogColor >> 16) & 0xFF) / 255.0f;
    c[3][1] = ((in.fogColor >> 8) & 0xFF) / 255.0f;
    c[3][2] = (in.fogColor & 0xFF) / 255.0f;
    c[3][3] = weight;
    for (int r = 0; r < 3; ++r)
        for (int j = 0; j < 3; ++j)
            c[4 + r][j] = in.v2w[r][j];
    // the sky's haze (c11.w = 0 when there is none: no haze, the colours unused)
    if (haze)
        memcpy(c[7], g_hazeCopy[7], sizeof(float) * 4 * 10);
    // the shafts: only if the texture was drawn this frame
    c[18][0] = g_volFrame == g_frame ? g_volStrength : 0.0f;
    c[18][1] = g_volDistance;
    g_tailFrame = g_frame;
}

static void RunPass(IDirect3DDevice9* dev)
{
    BYTE* gx = kGxDevice;
    IDirect3DSurface9* depth = NULL;
    if (FAILED(dev->GetDepthStencilSurface(&depth)) || !depth)
        return;
    D3DSURFACE_DESC dd = {};
    IDirect3DTexture9* depthTex = NULL;
    depth->GetDesc(&dd);
    if (dd.Format != kIntz || FAILED(depth->GetContainer(kIidTexture, (void**)&depthTex))) {
        if (!g_saidNoDepth)
            Log("the bound depth buffer is not readable (format 0x%08X): height fog and soft particles stay "
                "off (needs [Lighting] Hooks = 1, gxApi d3d9, no multisampling)", (unsigned)dd.Format);
        g_saidNoDepth = true;
        depth->Release();
        return;
    }
    D3DVIEWPORT9 vp;
    float view[16], proj[16];
    IDirect3DSurface9* rt = NULL;
    if (FAILED(dev->GetViewport(&vp)) || !vp.Width || !vp.Height || !ReadMatrices(gx, view, proj) ||
        FAILED(dev->GetRenderTarget(0, &rt)) || !rt) {
        depthTex->Release();
        depth->Release();
        return;
    }
    float range[2];
    memcpy(range, gx + kGx_DepthRange, sizeof(range));
    if (Finite(range, 2) && range[0] >= 0.0f && range[1] <= 1.0f && range[1] - range[0] > 0.01f) {
        vp.MinZ = range[0];
        vp.MaxZ = range[1];
    }
    float ext = vp.MaxZ - vp.MinZ;
    if (!(ext > 0.01f)) { vp.MinZ = 0.0f; ext = 1.0f; }

    AtmosInputs in = {};
    in.vp = vp;
    memcpy(in.proj, proj, sizeof(in.proj));
    in.depthA = vp.MinZ + ext * (1.0f + proj[10]) * 0.5f;
    in.depthB = ext * proj[14] * 0.5f;
    in.farLimit = 1e5f;
    BYTE* wf = kWorldFrame;
    if (wf && Readable(wf + kWf_FarClip, 4)) {
        float fc = *(float*)(wf + kWf_FarClip);
        if (_finite(fc) && fc > 10.0f) in.farLimit = fc * 0.98f;
    }
    // view -> world z row (the view's rotation inverted is its transpose)
    in.worldZ[0] = view[8]; in.worldZ[1] = view[9]; in.worldZ[2] = view[10]; in.worldZ[3] = 0;
    float camT = -(view[12] * view[8] + view[13] * view[9] + view[14] * view[10]);
    bool rel = fabsf(view[12]) + fabsf(view[13]) + fabsf(view[14]) < 1.0f;
    in.camZ = rel && Finite(kCameraPos, 3) ? kCameraPos[2] + camT : camT;
    in.fogColor = kFogColor;
    in.fogEnd = _finite(kFogEnd) ? kFogEnd : 1000.0f;
    bool outdoors = true, hasFeet = false;
    DWORD moveFlags = 0;
    PlayerOutdoors(outdoors, in.feet, &hasFeet, &moveFlags);
    g_outdoor += ((outdoors ? 1.0f : 0.0f) - g_outdoor) * 0.1f;
    in.outdoor = g_outdoor;
    static LightingVolume vol;
    in.vol = g_volOn && Lighting_TakeVolume(vol) ? &vol : NULL;

    // weather: what falls, how soaked the world is, and the camera for the drops
    float camW[3] = { 0, 0, 0 };
    if (Finite(kCameraPos, 3)) memcpy(camW, kCameraPos, 12);
    DWORD direct = Readable((const void*)0x00D38BD8, 4) ? *(const DWORD*)0x00D38BD8 : 0x00C0C0C0;
    for (int i = 0; i < 3; ++i) {
        in.light[i] = ((direct >> (16 - 8 * i)) & 255) / 255.0f;
        for (int j = 0; j < 3; ++j) {
            in.v2w[i][j] = view[i * 4 + j];
            g_drop.w2v[i][j] = view[j * 4 + i];
        }
        in.v2w[i][3] = camW[i];
    }
    ReadWeather(g_weather);
    UpdateWetness(g_weather, camW, GetTickCount());
    in.wet = g_wet;
    in.rain = g_weather.type == 1 ? g_weather.intensity : 0.0f;
    g_drop.frame = g_frame;
    g_drop.vp = vp;
    g_drop.proj[0] = proj[0]; g_drop.proj[1] = proj[5]; g_drop.proj[2] = proj[8]; g_drop.proj[3] = proj[9];
    memcpy(g_drop.cam, camW, 12);
    memcpy(g_drop.light, in.light, 12);
    if (!hasFeet) {                    // no player: under the camera
        in.feet[0] = camW[0]; in.feet[1] = camW[1]; in.feet[2] = in.camZ - 2.0f;
    }
    MistAnchor(in.feet, moveFlags, in.camZ);
    in.mistGround = g_mistGround;
    g_drop.outdoor = g_outdoor;

    float base = FogBase(in.camZ, Finite(kCameraPos, 3) ? kCameraPos : NULL);
    bool haze = Sky_HazeConstants(g_hazeCopy);
    bool ran = RenderAtmosphere(dev, depth, depthTex, dd, rt, in, g_fog != 0, base);
    if (ran)
        MakeTailConstants(in, base, haze);
    if (!ran) {
        if (!g_failed) Log("could not create the pass objects this frame");
    } else if (!g_saidRun) {
        g_saidRun = true;
        Log("first frame: depth copy %ux%u, height fog %d (density %.4f, falloff %.1f, start %.0f, max %.2f; "
            "camera z %.1f, base %.1f, fog colour %08X, fog %.0f..%.0f yd, weight %.2f), soft particles %d "
            "(range %.2f yd), volumetrics %d, ground mist %d (strength %.2f, weight %.2f, feet z %.1f%s)", g_zW, g_zH,
            g_fog, g_fogDensity, g_fogFalloff, g_fogStart, g_fogMax, in.camZ, base, in.fogColor, kFogStart, in.fogEnd,
            g_lastFogA, g_soft, g_softRange, g_volOn, g_mist, g_mistStrength, g_lastMistA, in.feet[2],
            hasFeet ? "" : ", no player: under the camera");
    }
    if (g_frame % 3600 == 0)
        Log("frame %lu: particle-pass draws %u, softened %u (no depth copy %u, opaque %u, other blend %u, shaders "
            "not patchable %u); shaders patched vs %d / ps %d; fog colour %08X end %.0f yd, weight %.2f, camera z "
            "%.1f, base %.1f", g_frame, g_spDraws, g_spSoft, g_spNoDepth, g_spOpaque, g_spBlend, g_spShader, g_vsN,
            g_psN, in.fogColor, in.fogEnd, g_lastFogA, in.camZ, base);
    if (g_frame % 3600 == 0 && g_transOk)
        Log("frame %lu: transparent-pass draws %u, fogged %u (blend unknown %u, shaders not patchable %u, no "
            "constants this frame %u); sky haze %d, fog tail %s", g_frame, g_ftDraws, g_ftFogged, g_ftBlend,
            g_ftShader, g_ftStale, haze ? 1 : 0, !g_fogTrans ? "off" : g_tail.ok ? "on" : "unreadable");
    if (g_frame % 3600 == 0 && g_volOn)
        Log("frame %lu: volumetrics drawn %u frames; this frame atlas %d, sun weight %.2f, lights %d", g_frame,
            g_volFrames, in.vol && in.vol->atlas ? 1 : 0, in.vol ? in.vol->sunWeight : 0.0f,
            in.vol ? in.vol->lights : 0);
    rt->Release();
    depthTex->Release();
    depth->Release();
}

// After the client's own weather pass (camera above water).
static void __cdecl Atmos_Weather()
{
    if (g_failed || !g_active || !g_precip || g_drop.frame != g_frame || !g_zValid) return;
    __try {
        BYTE* gx = kGxDevice;
        IDirect3DDevice9* dev = gx ? *(IDirect3DDevice9**)(gx + kGx_D3DDevice) : NULL;
        if (!dev || dev != g_dev || dev->TestCooperativeLevel() != D3D_OK) return;
        FrameCheck_Enter(dev, kFcWeather);
        int n = RenderDrops(dev, g_drop, g_weather, (GetTickCount() % 600000u) / 1000.0f);
        FrameCheck_Leave(dev, kFcWeather);
        if (n && !g_saidRain) {
            g_saidRain = true;
            Log("weather: type %d intensity %.2f, wetness %.2f: %d of our own drops (density %.2f)", g_weather.type,
                g_weather.intensity, g_wet, n, g_precipDensity);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_precip = 0;
        Log("fault 0x%08lX drawing rain / snow: off for this session", GetExceptionCode());
    }
}

static __declspec(naked) void WeatherThunk()
{
    __asm {
        call dword ptr [g_weatherOrig]
        pushad
        pushfd
        call Atmos_Weather
        popfd
        popad
        ret
    }
}

static void __cdecl Atmos_Frame()
{
    ++g_frame;
    g_zValid = false;
    if (g_failed) return;
    __try {
        Poll();
        if (!g_active || (!g_fog && !g_soft && !g_volOn && !g_precip && !g_wetOn && !g_mist))
            return;
        BYTE* gx = kGxDevice;
        IDirect3DDevice9* dev = gx ? *(IDirect3DDevice9**)(gx + kGx_D3DDevice) : NULL;
        if (!dev || dev->TestCooperativeLevel() != D3D_OK)
            return;
        FrameCheck_Enter(dev, kFcAtmos);
        RunPass(dev);
        FrameCheck_Leave(dev, kFcAtmos);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_failed = true;
        g_zValid = false;
        Log("fault 0x%08lX in the pass: height fog and soft particles off for this session", GetExceptionCode());
    }
}

// Replaces the call at 0x4F9138 (lighting's thunk, or `call 0x780640`): that
// first (it returns eax = &camera position, which the caller uses), then ours.
static __declspec(naked) void FrameThunk()
{
    __asm {
        call dword ptr [g_frameNext]
        pushad
        pushfd
        call Atmos_Frame
        popfd
        popad
        ret
    }
}

// ------------------------------------------------------------------- install
void Atmosphere_Install()
{
    if (g_installed) return;
    g_installed = true;
    if (!g_hooks) {
        Log("[Atmosphere] Hooks = 0: renderer left alone");
        return;
    }
    if (!Sig(kLightBlockFn, kLightBlockSig, sizeof(kLightBlockSig), "world light block 0x7ECEF0"))
        return;
    DWORD next = CallTarget(kSiteFrame);
    if (next != kFrameStock && !InThisModule(next)) {
        Log("disabled: 0x%08X calls 0x%08lX (another mod?)", kSiteFrame, next);
        return;
    }
    g_cvarOk = Sig(kCVarLookup, kCVarLookupSig, sizeof(kCVarLookupSig), "CVar lookup");
    g_outdoorOk = Sig(kGetActiveGuid, kGetActiveGuidSig, sizeof(kGetActiveGuidSig), "active player guid") &&
                  Sig(kObjectPtr, kObjectPtrSig, sizeof(kObjectPtrSig), "ObjectPtr") &&
                  Sig(kUnitOutdoors, kUnitOutdoorsSig, sizeof(kUnitOutdoorsSig), "unit outdoors");
    g_frameNext = next;
    if (!WriteCall(kSiteFrame, (void*)&FrameThunk)) {
        Log("disabled: could not patch 0x%08X", kSiteFrame);
        return;
    }
    if (!Sig(kWeatherFn, kWeatherSig, sizeof(kWeatherSig), "weather pass") ||
        CallTarget(kSiteWeather) != kWeatherFn || !WriteCall(kSiteWeather, (void*)&WeatherThunk))
        Log("the weather pass is not hooked: no rain or snow of ours (wet ground unaffected)");
    g_partOk = Sig(kBatchFn, kBatchSig, sizeof(kBatchSig), "particle batch pass") &&
               Sig(kRibbonFn, kRibbonSig, sizeof(kRibbonSig), "ribbon pass") &&
               CallTarget(kSiteBatch) == kBatchFn && CallTarget(kSiteRibbon) == kRibbonFn &&
               WriteCall(kSiteBatch, (void*)&BatchThunk) && WriteCall(kSiteRibbon, (void*)&RibbonThunk);
    if (!g_partOk)
        Log("the particle passes are not hooked: soft particles off (height fog unaffected)");
    LoadTail();
    g_transOk = g_tail.ok && Sig(kSceneDrawFn, kSceneDrawSig, sizeof(kSceneDrawSig), "M2 scene pass draw");
    for (int i = 0; i < 3 && g_transOk; ++i)
        if (CallTarget(kSiteTransparent[i]) != kSceneDrawFn) {
            Log("0x%08lX calls 0x%08lX, not the scene pass draw (another mod?)", kSiteTransparent[i],
                CallTarget(kSiteTransparent[i]));
            g_transOk = false;
        }
    for (int i = 0; i < 3 && g_transOk; ++i)
        if (!WriteCall(kSiteTransparent[i], (void*)&TransparentThunk)) {
            Log("could not patch 0x%08lX", kSiteTransparent[i]);
            g_transOk = i > 0;         // the ones before stay hooked and work
            break;
        }
    if (!g_transOk)
        Log("the transparent model passes are not hooked: see-through models and particles miss the haze");
    Log("installed (follows %s, now %s; HeightFog %d, GroundMist %d, SoftParticles %d, Volumetrics %d, "
        "FogTransparent %d; chained after 0x%08lX)", kCVarName, g_active ? "on" : "off", g_fog, g_mist, g_soft,
        g_volOn, g_fogTrans, next);
}
