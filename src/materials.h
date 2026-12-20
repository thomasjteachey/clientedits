// materials.h - per-pixel material lighting for the 3.3.5a world: surface
// detail (bumps from the textures' own light and dark) and a specular sheen in
// the sun's colour, on terrain, buildings and models. The "Surface detail"
// controls on Video Options > Centurion Graphics > World. See materials.cpp
// for the Wow.exe addresses, materials_shaders.hlsl for the shading.
#pragma once

// Read [Materials] from AnimSpeedFix.ini (dir = folder of this DLL, with the
// trailing backslash). Safe with no ini present.
void Materials_LoadSettings(const char* dir);

// Chain onto the world frame hook at 0x4F9138, ahead of lighting.cpp's pass
// (so its shadows and occlusion darken our sheen too). Must run after
// Lighting_Install. Fails safe on any mismatch.
void Materials_Install();
