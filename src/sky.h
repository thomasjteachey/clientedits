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

// Darker nights: how far into the night the world is darkened right now, 0..1
// (time of day x the player being outdoors on an open-world map; 0 when off).
// postfx.cpp lowers auto exposure's ceiling by it, so the eye does not just
// adapt the night back to day brightness.
float Sky_NightDarkness();

// The aerial perspective of this frame's sky pass, for atmosphere.cpp's fog on
// transparent draws: sky_shaders.hlsl's pixel constants c0..c18 (c4..c6 view
// rows, c7..c16 sun and bands, c11.w haze max, c12.w haze per yard). False when
// the sky drew no haze since the last call (each pass's constants are taken once).
bool Sky_HazeConstants(float out[19][4]);
