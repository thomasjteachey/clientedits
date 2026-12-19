// lighting.h - screen-space ambient occlusion and sun contact shadows drawn
// into the world between the solid geometry and the water (phase 1 of the
// "modern lighting" work). See lighting.cpp for the Wow.exe addresses and the
// Direct3D plumbing, lighting_shaders.hlsl for the effect itself.
#pragma once

// Read [Lighting] from AnimSpeedFix.ini (dir = folder of this DLL, with the
// trailing backslash). Safe with no ini present - the feature stays OFF.
void Lighting_LoadSettings(const char* dir);

// Verify the device-creation and world-render call sites, then re-point them.
// Must run before the client creates its Direct3D device (DllMain does).
// Fails safe on any mismatch: logs and leaves the stock renderer alone.
void Lighting_Install();

// Register the centurionGraphics CVar (the Video > Effects checkbox). Called from
// nametag.cpp's world-Lua hook, like the gamepad CVars.
void Lighting_WorldLuaReady();
