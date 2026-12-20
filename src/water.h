// water.h - Forever-style water for the 3.3.5a world: refraction, depth colour,
// screen-space reflections, soft shores with foam and a sun glint, drawn over
// the client's own liquid (its colour and texture stay the water's identity).
// See water.cpp for the Wow.exe addresses (docs/WATER_RE.md), water_shaders.hlsl
// for the effect.
#pragma once
#include <windows.h>
#include <d3d9.h>

// Read [Water] from AnimSpeedFix.ini (dir = folder of this DLL, with the
// trailing backslash). Safe with no ini present.
void Water_LoadSettings(const char* dir);

// Verify the liquid call site and re-point it. Fails safe on any mismatch.
void Water_Install();

// lighting.cpp's DrawPrimitive / DrawIndexedPrimitive hooks: while the world's
// liquid pass runs (Water_Armed), BeforeDraw tells a liquid draw (by its pixel
// shader) from the rest and, for the first one of the frame, copies the scene
// and its depth. After the game's draw, AfterDraw draws it once more into the
// liquid mask and our own depth buffer, then puts the game's state back.
bool Water_Armed();
bool Water_BeforeDraw(IDirect3DDevice9* dev);
void Water_AfterDraw(IDirect3DDevice9* dev, bool indexed, D3DPRIMITIVETYPE prim, INT base, UINT minIndex,
                     UINT numVerts, UINT start, UINT count);

// The three above as lighting.cpp calls them: Water_Install registers them
// (Lighting_SetWaterHooks, lighting.cpp), so lighting.cpp builds without water.cpp.
struct WaterHooks {
    bool (*armed)();
    bool (*before)(IDirect3DDevice9* dev);
    void (*after)(IDirect3DDevice9* dev, bool indexed, D3DPRIMITIVETYPE prim, INT base, UINT minIndex,
                  UINT numVerts, UINT start, UINT count);
};
void Lighting_SetWaterHooks(const WaterHooks& hooks);
