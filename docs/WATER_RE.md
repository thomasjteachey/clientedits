# Water: the 3.3.5a liquid render, and how water.cpp draws over it

Wow.exe 3.3.5a build 12340, read statically with `reversing/peexplore.py`
(2026-12-19). What is marked *verified offline* ran in
`scripts/water_offline_test.cpp` on a real D3D9 device; what is marked *to check
in a client* has not run in the game yet.

## Where the liquid is drawn

The world orchestrator 0x4F8EA0 draws, in order (camera above water):

| site | call | what |
|---|---|---|
| 0x4F911D | 0x823CB0 | opaque models |
| 0x4F9130 | 0x4F8A40 | spell-target decal |
| 0x4F9138 | 0x780640 | camera position; lighting.cpp's pass sits on this call |
| 0x4F9142..0x4F9154 | 0x681BA0, 0x682960, 0x77F010 | state for the transparent half |
| 0x4F9170 | **0x77F020** | **the liquid pass** (water.cpp's site) |
| 0x4F9175 | 0x77F030 | `[0xCD7544]` -> 0x78CA50 (three sub-lists: 0x78AE20, 0x78BA60, 0x78C3E0) |
| 0x4F9281 | 0x8C1010 | full-screen world effects; postfx.cpp's site |

`0x4F915B call 0x780620` returns `[0xCD8794]`; when it is non-zero the
orchestrator takes the other branch (0x4F9190): far clip, `0x823CB0(1)`,
**0x77F030 first, then 0x77F020 (0x4F91B0)**. That is the camera-under-water
order; water.cpp re-points that call too (`UnderThunk`, under water below).

0x77F020 is `jmp 0x790A80`:

```
0x790A80  call 0x781610
          test [0xCD774C], 0x1000000      ; liquid on (render flags)
          je   skip
          mov  ecx, [0xCD8610]            ; the liquid renderer
          push 1 / push 0xCD8F5C (camera)
          call 0x8A2240                   ; draws every visible liquid
skip:     jmp  0x79D5E0                   ; a timed list (fades), no liquid draws seen
```

0x8A2240 sits with the liquid material code (0x8A1760 .. 0x8A42xx). The
liquid classes are known by their RTTI names (strings only; no complete object
locators reference them in this build): `Liquid::CMaterialWater`,
`CMaterialWaterNoSpec`, `CMaterialProcWater`, `CMaterialMagma`, their `...FFP`
fixed-function twins, `CChunkGeomFactory` (map chunk MH2O/MCLQ),
`CMeshGeomFactory` (WMO MLIQ), `CWaveManager`, `CClientEnvironment`.

## The liquid shaders

Each material's constructor creates its shaders once (a static use count) with
CGxDevice vtable +0x110 `(CGxShader** out, type, path, name, 1)`, type 0 =
vertex, 4 = pixel. The handles:

| material (ctor) | vertex shader | pixel shader | water.cpp class |
|---|---|---|---|
| CMaterialProcWater (0x8A3E40) | 0xD44C24 `vsLiquidProcWater%s` | 0xD44C20 `psLiquidProcWater%s` | ocean (g) |
| CMaterialWater (0x8A3F70) | 0xD44C10 `vsLiquidWater` | 0xD44C0C `psLiquidWater` | lake (r) |
| CMaterialWaterNoSpec (0x8A4070) | 0xD44BFC `vsLiquidWaterNoSpec` | 0xD44BF8 `psLiquidWaterNoSpec` | lake (r) |
| CMaterialMagma (0x8A4190) | 0xD44BF4 `vsLiquidMagma` | 0xD44BF0 `psLiquidMagma` | magma (b) |

The `%s` of the procedural water is a variant suffix chosen by 0x8A1760; there
is one handle, so one shader per session. `proceduralOceanDepthTex` and
`proceduralWmoWaterTex` (strings next to them) say the procedural material
also draws WMO water; magma and slime share the magma material (LiquidType.dbc
picks the material and its textures). The material vtables: Magma 0xA595A4,
Water 0xA59544, WaterNoSpec 0xA59578 (written in the ctors).

The IDirect3DPixelShader9* lives inside the CGxShader at an offset this build
does not show statically; water.cpp finds it at run time (the first draw whose
D3D pixel shader is found in one of the four objects' first 0x100 bytes) and
logs `CGxShader+0x..`. *To check in a client: that line appears.*

## Why an overlay and not a replaced pixel shader

Replacing `psLiquid*` would need the stock shaders' inputs (their vertex
outputs, constants and samplers per material) and a rewrite per material.
The overlay keeps the client's own liquid exactly as drawn and only needs to
know which draws are liquid: each one is drawn a second time with the game's
own shaders and state, into our targets, which tells us where every liquid
surface is and of which class, without reading the game's shaders at all.

## water.cpp, frame by frame

1. **0x4F9170** -> `LiquidThunk`: `Water_Pre` arms (master `centurionGraphics`
   and `[Water] Enabled`), reads the camera (gx+0x1B00 view stack, gx+0xF88
   projection, camera 0xCD8F5C), the sun (`[0xCE04A8]+0x7C`, the light
   colours 0xD38BD4 / 0xD38BD8) and the far clip (`[0xB7436C]+0xB14`).
2. lighting.cpp's DrawPrimitive / DrawIndexedPrimitive hooks call
   `Water_BeforeDraw` while armed. A draw whose pixel shader is a liquid one
   is a liquid draw; for the first, `Snapshot`: StretchRect of the frame, the
   game's INTZ depth copied (one full-screen draw) into an R32F texture **and**,
   through `oDepth`, into our own INTZ depth buffer; a white class mask.
3. After the game's draw, `Water_AfterDraw` draws it again with everything the
   game set except: render target = the mask, colour writes = the class
   channel, blend zero/zero (that channel becomes 0), depth = our INTZ with
   writes on. The game's depth buffer is never written (*verified offline*: an
   object under the water drawn later is still visible).
4. After 0x77F020 returns, `Water_Post` copies the frame (now with the client's
   water) and draws `PS_Water` over every masked pixel.

`PS_Water` (src/water_shaders.hlsl): view position of the surface (our INTZ)
and of the floor (R32F), ray thickness and vertical depth; two drifting layers
of a generated tiling slope texture for the waves; refraction of the floor
(only where what is sampled lies below the surface); absorption from clear to
the zone's water colour (ocean 0.09/yd, lake 0.2/yd): LightIntBand 14..17 at
0xD38C0C (ocean shallow / deep, river shallow / deep), the colours the liquid
material itself reads (`[0xD38B00 + 0x10C + i*4]`, 0x8A2C9E), not the client's
frame, whose own texture and sun / moon highlight made a second kind of water
wherever the floor drops away (2026-12-20; the frame stands in when the colours
are unreadable); the world's fog (0xD38B90 start, 0xD38B94 end, colour
0xD38B8C) over the result, since the far-clip fade below never ran (the far
clip read gives nothing: logged `far 100000`); screen-space
reflection (22 growing steps through the floor depth, the sky colour from sky
pixels along the top of the view when it leaves the screen) weighted by
Schlick Fresnel; the sun's glint; foam on vertical depth under 0.7 yd (1.1 yd
for the sea) broken up by noise; a soft edge over 0.2 yd; fading back to the
client's water from 30 % to 60 % of the far clip (the client's fog is in its
own colour). Magma / slime: the client's colour, a dull glint, a soft edge.

## Verified offline (`scripts/water_offline_test.bat`, 23 checks)

Switch off = the client's frame bit for bit; pixels the liquid does not cover
untouched; liquid pixels change; the shallows show the floor more than the
client's water; the deep keeps the client's colour; the game's depth buffer,
render target, depth surface, viewport, render states, FVF and shaders come
back as they were (also between two liquid draws); the class mask (Debug 1);
magma within 0.06 of the client's colour; Reset with our targets released and
the pass running again after it.

## To check in a client

- The log shows `the liquid shaders' D3D pixel shader sits at CGxShader+0x..`
  and `first water frame: ... liquid draws lake N ocean N magma N` with non-zero
  counts near water. If no liquid is ever found, the log says
  `20000 draws in the liquid pass, none with a liquid shader`.
- Which material each liquid uses in practice: lakes and rivers should be
  `lake`, the sea `ocean`, WMO pools `ocean` or `lake`, magma and slime `magma`
  (Debug = 1 shows red / green / blue).
- Rivers: their flow comes from the client's texture (kept in the deep); our
  waves do not follow the flow direction.
- Fog: our water fades to the client's from 30 % of the far clip; if fogged
  zones show un-fogged water nearer than that, lower `[Water] FadeStart`.
- Cost: one extra draw per liquid draw, two frame copies, one full-screen pass.

## Published

client-tweaks 1.00093 (stealth-glide mirror 1.00059) from a2b2d16, and patch-enUS-A
1.00412 (CenturionWorld.lua, `framexml/staged-centurion-ui/spec_water_A.json`),
2026-12-19. Not yet seen in a client.

## Keys ([Water] in AnimSpeedFix.ini)

`Enabled` (centurionWater), `Reflections` (centurionWaterReflections),
`Waves` 0..2 (centurionWaterWaves), `FadeStart` / `FadeEnd` (fractions of the
far clip), `Debug` (1 class mask, 2 thickness / depth / foam), `Hooks` (0 =
the call site left alone).

## Under water (0x4F91B0)

Same snapshot and class mask as above; `PS_Under` then covers the whole world
viewport: the surface from below (Snell's window, cos 48.6 deg = 0.66, the dark
of total reflection outside it), caustics on up-facing floor (normal from the
depth's neighbours), a slight shimmer, and absorption toward the game's own fog
colour (`0xD38B8C`, the water colour while under). A frame with no surface in
view takes its snapshot after the pass. `[Water] Underwater / Caustics /
UnderwaterFog`; independent of `Enabled`.

## Ripples and wakes

Once a frame: `ClntObjMgrEnumVisibleObjects` (0x4D4B30), for units within 60 yd
the world query at `unit+0xB8`: `+0x7C & 0x20` = in liquid, `+0x80` = surface
height. Read statically: `0x77F1E0` returns exactly those to the swim update
`0x730D10`. A unit whose feet are 0.15..4 yd under the surface drops a ripple
every 0.8 yd moved (1.6 s when still), 32 live ones for 2.5 s. The shader draws
each only where the surface is within 0.8 yd of the height it was made at.

## To check in a client (under water and wakes)

- The log shows `first under-water frame:` on diving, with a sensible water colour.
- Whether the surface from below is drawn at all with the liquid shaders (mask),
  and the surface's look and the caustics' strength (`[Water] Caustics`).
- Wakes from other players and NPCs, not only your own: the client may fill the
  liquid fields of `unit+0xB8` less often for them.
