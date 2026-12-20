# Render scale with FSR 1.0: plan (not built)

Written 2026-12-20. Planned only: the weekly usage limit was nearly spent.

## Shape

One CVar `centurionRenderScale` (50..100 %, 100 = off and stock), under `centurionGraphics`.
Below 100 % the world is drawn into our own smaller colour + depth targets, then EASU
upscales into the back buffer and RCAS sharpens, both before the UI (hook `0x4F9281`).
Supersampling (above 100 %) can come later: same path, a box filter instead of EASU.

## The one design decision

Do not resize per pass. Redirect at the device and let every pass see a smaller "frame":

1. At world start (a new hook in orchestrator `0x4F8EA0`, before its first draw; still to be
   found) set RT0 and depth to the scaled targets.
2. While redirected, hooks on `SetRenderTarget` / `SetDepthStencilSurface` / `GetBackBuffer`
   answer with ours whenever the client (or our code) names the back buffer or the auto depth
   surface, and `SetViewport` scales rectangles meant for them.
3. At `0x4F9281`, before postfx: restore the real targets; postfx runs on the scaled image,
   then EASU + RCAS writes the back buffer. The outline line and the UI are drawn at full size.

`lighting.cpp` already hooks those same slots and `0x4F9138`, so this needs its owner's
review: the order of the two hook chains decides what lighting sees.

## What assumes the back-buffer size today (all must be checked)

| Where | What |
|---|---|
| lighting.cpp:515 | takes the frame from `GetBackBuffer` |
| lighting.cpp ~3022..3340 | targets and constants sized from the depth/RT desc (follows if redirected) |
| atmosphere.cpp ~1046 | full-size viewport from the RT desc (follows) |
| water.cpp | frame and depth copies sized from the game RT (follows) |
| outline.inl `OutlineMaskDraw` | "is this the back buffer" test must compare with the scaled colour target |
| postfx.cpp `EnsureObjects` | two users of different sizes per frame once EASU exists: do not recreate the copy each pass |
| client | full-screen glow/death effects (`0x8C1010`), mouse picking (uses window size: must stay full), portraits and minimap render targets (must not be redirected) |

## FSR 1.0

AMD's FidelityFX FSR 1 is MIT licensed (`ffx_fsr1.h`). Port EASU (12 taps) and RCAS to
ps_3_0 in `postfx_shaders.hlsl`; EASU needs `Gather`, which D3D9 lacks, so use 12 point
samples. RCAS replaces our sharpen while the scale is below 100 %.

## Order of work

1. Find the world-start hook; redirect with a bilinear blit only; test lighting/water/outline
   offline and in a client.
2. EASU + RCAS.
3. Slider on the Image page; supersampling.
