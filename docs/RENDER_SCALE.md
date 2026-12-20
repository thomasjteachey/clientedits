# Render scale with FSR 1.0

Built 2026-12-20 (`src/renderscale.cpp`, the upscale in `src/postfx.cpp` /
`postfx_shaders.hlsl`). CVar `centurionRenderScale` / `[PostFX] RenderScale`,
50..100 %, 100 = off and stock, only under `centurionGraphics`.

## How

The targets are swapped at the device, so no pass is resized.

| when | what |
|---|---|
| `0x4F8F42` (`call 0x8C1770`, before the orchestrator's clear and first draw) | RT0 and depth := our scaled targets |
| while redirected | `SetRenderTarget(back buffer)` and `SetDepthStencilSurface(client depth)` give ours; `StretchRect` from/to the back buffer and the scissor are scaled |
| `0x6A9B1D` (the client's only `SetViewport`) | the client's window-pixel rectangle is scaled |
| `0x4F9281` (postfx) | post pass on the scaled picture (no sharpen), real targets back, EASU, RCAS, then the outline's line at full size |
| `0x4FB03D` (`call 0x4F8EA0`) | a redirect left open (early exit) is closed with a bilinear stretch |

The device hooks are installed by lighting's CreateDevice hook before its own,
so they sit underneath: lighting's trackers see the client's surfaces, and
`RenderScale_ClientDepth` covers a pass that puts our depth back.

The client caches its back buffer and depth pointers at device setup
(gx `+0x3B3C` / `+0x3B40`) and uses them for every target switch and screen
copy, which is why catching those pointers is enough.

A new pass that runs inside the world needs nothing: size it from the bound
target or depth, never from the window or the back buffer. A pass after
`0x4F9281` sees the full-size frame.

## Verified offline (`scripts/postfx_offline_test.bat`, `lighting_offline_test.bat`)

The redirect and restore, the client's pointer calls, texture targets keeping
full depth, viewport/scissor scaling, EASU closer to a full-size render than a
bilinear stretch with no overshoot, RCAS sharpening, the outline mask and line,
Reset in the middle of a redirect, and lighting's depth tracker.

## To check in a client

- The whole look at 77 / 67 / 50 %, above and under water, indoors, with weather.
- Full-screen effects (glow with Bloom off, death, drunk, invisibility): they
  copy the screen.
- Shadows, AO, bounced light and sun shafts at a scale, and switching the scale
  while playing (their targets are rebuilt).
- 3D unit names and the spell-target decal: drawn with the world, so softer.
- Mouse picking and nameplates (window pixels: should be unchanged).
- Alt-Tab, window resize, minimap and character portraits.
- Frame rate at 100 % versus 67 %.

## Not built

Supersampling (above 100 %): the same path with a box filter instead of EASU.
