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
// Ground clutter ahead of every pass on 0x4F9138: call after the last module that chains there.
void Lighting_InstallClutterOrder();

// Register the centurionGraphics CVar (the Video > Effects checkbox). Called from
// nametag.cpp's world-Lua hook, like the gamepad CVars.
void Lighting_WorldLuaReady();

// What the volumetric fog (atmosphere.cpp) reads of this frame's lighting pass:
// the sun shadow atlas with its view -> texel rows, the sun, and the nearest
// point lights, all in this frame's view space.
struct IDirect3DTexture9;
struct LightingVolume {
    IDirect3DTexture9* atlas;          // INTZ, cascades (atlasH square) side by side; NULL: no map this frame
    float rows[2][3][4];               // per cascade: texel u, texel v, depth = dot(row, (view pos, 1))
    float split, distance;             // view z: the far cascade from here; no map beyond
    float atlasW, atlasH, bias[2];     // depth bias per cascade
    int   cascades;
    float sunV[3];                     // toward the sun, view
    float sunCol[3];                   // the game's direct light colour
    float sunWeight;                   // 0..1: the sun above the horizon and the player outdoors
    int   lights;
    struct { float pos[3], radius, col[3]; } light[16];
};
// True once per frame the lighting pass ran; the pointers hold until Present.
bool Lighting_TakeVolume(LightingVolume& out);

// True while the game's own shadow scene draws: its draws go into the shadow
// map and its target / viewport / render state sets are held, so a module that
// binds a target or sets states around one of its draws (outline.inl's mask)
// would hand our shadow-map state back to the game as its own. Stay out then.
bool Lighting_InShadowScene();
