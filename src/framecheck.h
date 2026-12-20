// framecheck.h - the dark-screen catcher (framecheck.inl, built inside
// lighting.cpp). Every graphics pass brackets itself with Enter / Leave; Leave
// logs what the pass left changed on the device (target, depth, viewport,
// shaders, the render states the interface needs). [FrameCheck] Enabled.
#pragma once

struct IDirect3DDevice9;

enum { kFcLighting = 0, kFcScene, kFcWater, kFcAtmos, kFcWeather, kFcSky, kFcMaterials, kFcPostFx, kFcCount };

// targets = false: the pass changes the target / depth / viewport on purpose
// (postfx under render scale ends the redirect), so only states are compared.
void FrameCheck_Enter(IDirect3DDevice9* dev, int pass, bool targets = true);
void FrameCheck_Leave(IDirect3DDevice9* dev, int pass);
