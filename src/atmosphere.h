// atmosphere.h - height fog and soft particles for the 3.3.5a world (the
// Centurion Graphics page's "Height fog" and "Soft particles"). See
// atmosphere.cpp for the Wow.exe addresses, atmosphere_shaders.hlsl for the fog.
#pragma once
#include <windows.h>

struct IDirect3DDevice9;

// Read [Atmosphere] from AnimSpeedFix.ini (dir = folder of this DLL, with the
// trailing backslash). Safe with no ini present.
void Atmosphere_LoadSettings(const char* dir);

// Verify and re-point the call sites. Must run after Lighting_Install (it
// chains onto lighting's hook at 0x4F9138). Fails safe on any mismatch.
void Atmosphere_Install();

// Called by lighting.cpp's DrawPrimitive / DrawIndexedPrimitive hooks around
// the real draw: inside a particle or ribbon pass, BeforeDraw swaps in the
// depth-aware copies of the draw's shaders and returns true; AfterDraw then
// puts the game's shaders and state back.
bool Atmosphere_BeforeDraw(IDirect3DDevice9* dev);
void Atmosphere_AfterDraw(IDirect3DDevice9* dev);
