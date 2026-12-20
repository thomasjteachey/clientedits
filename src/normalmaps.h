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
};
void NormalMaps_Configure(const NormalMapSettings& s);

// lighting.cpp's DrawPrimitive / DrawIndexedPrimitive hooks, around the real
// draw: an opaque world draw gets its patched shader, its normal map in s7 and
// the G-buffer as render target 1; AfterDraw puts the game's back.
bool NormalMaps_BeforeDraw(IDirect3DDevice9* dev);
void NormalMaps_AfterDraw(IDirect3DDevice9* dev);

// The G-buffer this frame's world drew into (w x h), or NULL. materials.cpp
// calls it in its pass, then NormalMaps_EndWorld: nothing more is written until
// the next frame.
IDirect3DTexture9* NormalMaps_GBuffer(UINT w, UINT h);
void NormalMaps_EndWorld();
