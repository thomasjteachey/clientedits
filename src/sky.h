// sky.h - the Forever-style sky for the 3.3.5a world (Centurion Graphics >
// World > Sky): a scattering sky in the zone's own colours, layered clouds and
// aerial perspective. See sky.cpp for the Wow.exe addresses, sky_shaders.hlsl
// for the effect, docs/SKY_RE.md for how the stock sky works.
#pragma once
#include <windows.h>

// Read [Sky] from AnimSpeedFix.ini (dir = folder of this DLL, with the trailing
// backslash). Safe with no ini present.
void Sky_LoadSettings(const char* dir);

// Chain onto the frame hook at 0x4F9138. Must run after Lighting_Install and
// before Atmosphere_Install, so a frame runs lighting, then the sky, then the
// height fog and sun shafts. Fails safe on any mismatch.
void Sky_Install();
