// renderscale.h - the world drawn into smaller colour and depth targets
// (renderscale.cpp; the upscale is postfx.cpp's).
#pragma once
#include <windows.h>
#include <d3d9.h>

// Hook the device's target methods. lighting.cpp calls this from its
// CreateDevice hook BEFORE its own device hooks, so ours sit underneath and
// everything above (the client, every pass) sees the scaled targets as the
// frame's targets. Idempotent; without that call it happens at the first frame.
bool RenderScale_HookDevice(IDirect3DDevice9* dev);

// Patch the client (world start, world end safety, viewport). False: stock.
bool RenderScale_Install(const char* dir);

// The scale the next world is drawn at, 0.5 .. 1 (1 = off and stock).
void RenderScale_SetScale(float scale);

// The two client hooks' bodies (also the offline test's way in). Begin: swap the
// bound back buffer and depth for scaled ones. ClientViewport: the client's own
// SetViewport, in window pixels.
bool RenderScale_Begin(IDirect3DDevice9* dev);
HRESULT __stdcall RenderScale_ClientViewport(IDirect3DDevice9* dev, const D3DVIEWPORT9* vp);

bool RenderScale_Active();                    // the targets are redirected now
IDirect3DTexture9* RenderScale_Scene();       // the scaled colour texture (while active)

// Put the real targets back. blit: also stretch the scaled picture over the
// back buffer (bilinear; the fallback when nothing better follows).
void RenderScale_End(bool blit);

// The client's depth surface for ours: lighting.cpp keeps track of the depth
// buffer by pointer.
IDirect3DSurface9* RenderScale_ClientDepth(IDirect3DSurface9* s);

// rt is the surface the world is being drawn into: the back buffer, or the
// scaled colour target standing in for it.
bool RenderScale_IsWorldTarget(IDirect3DDevice9* dev, IDirect3DSurface9* rt);
