// normalmaps.h - texture normal maps for the 3.3.5a world (material lighting,
// phase 2): every game texture is tagged with its BLP name when the client
// creates its Direct3D texture; at the first world draw that uses it, its
// normal map is loaded (<tex>_n.blp from the MPQs) or generated from the
// diffuse itself; the world's own pixel shaders are patched to write the
// surface's normal-map slopes into a second render target (the G-buffer) that
// materials.cpp reads. See normalmaps.cpp.
#pragma once
#include <windows.h>

struct IDirect3DDevice9;
struct IDirect3DTexture9;

// Verify and re-point the 7 call sites of the D3D backend's texture create.
// Fails safe on any mismatch (no names: maps are generated, never loaded).
void NormalMaps_Install(const char* dir);

// materials.cpp's settings, each frame: on = the master switch, surface detail
// and the "Texture normal maps" box all on.
struct NormalMapSettings {
    bool  on;
    bool  loadFiles;         // look for <tex>_n.blp
    bool  generate;          // make one from the diffuse when there is none
    float genStrength;       // height in texels per unit of log luma
    float roughScale;        // local contrast -> roughness (as the screen-space path)
    int   perFrame;          // maps loaded / generated per frame at most
    int   maxSize;           // generated maps no larger than this (texels, <= 512)
    float mapScale;          // the map bumps' strength (Bumps x MapStrength), for other passes
    float fadeStart;         // the map bumps fade out between these (yards)
    float fadeEnd;
    bool  unitBumps;         // [Materials] ModelBumps: bumps on characters, creatures and
                             // their gear too; off = they draw flat (still mapped, so the
                             // screen-space detail does not take over there either)
};
void NormalMaps_Configure(const NormalMapSettings& s);

// lighting.cpp's DrawPrimitive / DrawIndexedPrimitive hooks, around the real
// draw: an opaque world draw gets its patched shader, the maps of the textures
// it reads (stage K's at stage 8 + K) and the G-buffer as render target 1;
// AfterDraw puts the game's back.
bool NormalMaps_BeforeDraw(IDirect3DDevice9* dev);
void NormalMaps_AfterDraw(IDirect3DDevice9* dev);

// The G-buffer this frame's world drew into (w x h), or NULL. materials.cpp
// calls it in its pass, then NormalMaps_EndWorld: nothing more is written until
// the next frame.
IDirect3DTexture9* NormalMaps_GBuffer(UINT w, UINT h);
void NormalMaps_EndWorld();

// For lighting.cpp's point lights and bounce light, later in the same frame:
// the G-buffer (or NULL) and its shader constant (on, strength, fade start,
// 1 / (fade end - fade start)).
IDirect3DTexture9* NormalMaps_GBufferInfo(UINT w, UINT h, float c[4]);
