# How WoW Forever draws water

Studied 2026-12-20 from Forever's own shader files and data (build
1.60.1.71542, product `wowf`), the same way as the point lights
(docs/FOREVER_POINT_LIGHTS.md): shaders read out of the local CASC storage and
disassembled with d3dcompiler_47, tables read with a small WDC5 reader. The
executable was not decompiled or dumped. This page describes the technique in
our own words; no shader code is copied.

## Where it is

The liquid pixel shaders are one run of FileDataIDs, found by what they do
(two-channel normal maps sampled at four scrolling coordinates, a scene-colour
and a linear-depth read at the screen position, a fresnel term, the sun's
highlight, foam near the shore, the froxel fog volume at the end):

| FileDataID | Variants | What it is |
|---|---|---|
| 2977220 | 144 | water without refraction ("low"): alpha-blended over the scene, reflection only |
| 2977221 | 96 | water with refraction, no depth colour (WMO / procedural water) |
| **2977223** | 108 | **the full water**: refraction, shallow -> deep colour, foam, reflections (the reference here) |
| 2977225 | 36 | a smaller relative of the same (vertex colour, ripple sim; not studied further) |
| 2977214..2977219, 2977222 | | textured liquids (most likely magma, slime and the newer lava): an animated diffuse texture decoded with gamma 2.2 |

Their vertex shaders are 2977830..2977836 (2977836 feeds 2977223).

Variants inside a family switch features on and off (refraction, screen-space
reflection, the dynamic ripple simulation, the fog model), which is how the
"Liquid Detail" setting scales.

## Inputs

**Vertex data** (per liquid vertex): position, a colour (rgb), and two texture
coordinates. The first coordinate (in units of 1/32) drives the wave layers
and the foam; the second drives a per-chunk mask / depth lookup.

**The vertex shader** produces:
- the view-space position (its z is the surface's view depth) and the
  camera-relative world position (the view vector);
- four wave-map coordinates: a coarse pair and a fine pair (the fine pair is
  the coarse one scaled up 32x by a constant), each pair turned by a 2x2
  matrix and scrolled by a constant per frame;
- two foam coordinates: one tiling 7.125 times per texture unit, one wandering
  slowly in a small circle (sine / cosine of time and position, amplitude 0.05
  to 0.1);
- the clip position (for screen coordinates) and the world position relative
  to the ripple simulation's centre.

**Textures** (full variant):

| Slot | Content |
|---|---|
| bump | one texture holding two normal-map layers, one in .xy and one in .zw |
| scene colour | the frame so far (refraction, and the source for screen-space reflection) |
| scene depth | linear view depth of the frame so far |
| reflection | a reflection image, read at the surface point's own screen position (a mirrored render; most likely just the sky) |
| foam | a foam texture, gamma-decoded |
| depth texture | per chunk: how deep the water is (`proceduralRiverDepthTex` / `proceduralOceanDepthTex`), remapped by a small polynomial |
| ripple sim | two height-map cascades around the camera, each with two frames blended (wakes from units) |
| fog volume | the froxel fog (3D texture, cube-root depth slices) |

**Data** (LiquidType.db2, WDC5): Water uses `XTextures\river\lake_a.%d.blp`
(the same animated texture names as 3.3.5), `XTextures\ocean\newoceanbump.blp`
(the two-layer bump map) and `XTextures\foam\waterchop7bw.blp` (foam), with
`proceduralRiverDepthTex`; Ocean uses `ocean_h.%d.blp` with
`proceduralOceanDepthTex`. The float block holds the shader's per-liquid
numbers. Water: 1, 0, 1, 1, 2.5, **90**, 1, 0.5, 0.5, 0.2, 0.7, 0.2, 0.1, 1,
0.5, 2.5. Ocean differs at five places: 0.7, 1, 0.25 (slots 6-8) and 1, 2
(slots 14-15). 90 is the specular power (3.3.5's own table has 300).

The 16 floats are the shader's cb1[36..39] (four registers, slot n = register
36 + n / 4, component n % 4). The full water shader reads five of them:

| Slot | Register | Use | Water | Ocean |
|---|---|---|---|---|
| 1 | cb1[36].y | foam strength (times the shore band) | 0 | 0 |
| 11 | cb1[38].w | wave strength 1: the slope, before it is made a normal | 0.2 | 0.2 |
| 9 | cb1[38].y | wave strength 2: that normal's xy, before the second normalise | 0.2 | 0.2 |
| 14 | cb1[39].z | diffuse sun on the water colour | 0.5 | 1 |
| 15 | cb1[39].w | specular (highlight + sheen) | 2.5 | 2 |

So the wave strength is per liquid type and is the same for lakes and the
sea; there is no player setting for it (the menu has Liquid Detail and PBR
Liquid Detail, which pick shader variants, and `rippleDetail` for the ripple
simulation). The classic Water and Ocean types have no shore foam at all
(slot 1 = 0); only the newer PBR liquid types set it. (WMO Ocean's slot 1 is
180 and Slow / Fast Ocean have power 0, so not every row is meaningful.) The colours and the
shallow / deep opacities come from the light (as in 3.3.5's LightIntBand /
LightParams: river 0.5 -> 1.0, ocean 0.75 -> 1.0 on most lights).

## The maths (full variant)

Notation: `V` = camera -> surface, normalised (world); `d` = distance to the
camera; `D` = scene view depth minus the surface's view depth (how far the view
ray goes through water, in view-z yards).

1. **Normal.** Each pair of wave samples gives a slope: one layer's .xy plus
   the other's .zw, minus 1. The fine pair is weighted 1.4, the coarse 2, and
   they blend by distance: coarse weight `min(0.2 + d / 1000, 1)`. So near the
   camera the fine layer rules; at 800 yd only the coarse one is left. The
   slope is scaled by a strength, made a normal (xy, 1), its xy scaled by a
   second strength and normalised again: big slopes level off instead of
   flipping the normal. Where the ripple simulation covers the water, its
   height-map gradients are added.
2. **Fresnel.** `fr = (1 - saturate(N . -V))^2`. Not Schlick: a square, and it
   drives almost everything below.
3. **Water colour.** A depth value (from the depth texture, or the vertex)
   blends the light's shallow colour + opacity to its deep colour + opacity.
   The colour is multiplied by the vertex colour and lit:
   `W = colour x (ambient + sun colour x saturate(sun.z))`.
4. **Refraction.** The scene colour is read at the screen position pushed by
   `0.1 x k x N.xy` (screen units), with
   `k = saturate(D / surface depth x 100 x (1.2 - fr))`: no push at the
   waterline, full push almost at once after it. If the pushed pixel is in
   front of the surface (something above the water), the push is dropped.
5. **Body.** `lerp(refraction, W, opacity x (1 - 0.1 fr))`.
6. **Reflection.** Screen-space: one read of the scene colour at the point
   128 yd along the reflected ray, projected; it counts only inside the screen
   (edges faded) and only for rays within about 60 degrees of level
   (`max(0.75 - R.z^2, 0) / 0.75`); otherwise a constant sky colour. Lower
   variants use the reflection image instead (read 20 yd along the view ray,
   bent by the normal). The reflection is then pushed **60 % toward W**, plus
   a second light's colour on W.
7. **Surface.** `lerp(body, reflection, 0.1 + 0.5 fr)`: never less than 10 %
   reflection, never more than 60 %, and that reflection is mostly water
   colour, so the water keeps its own colour at every angle.
8. **Sun.** Specular `pow(N . H, 90)` (faded by a distance window) **plus
   `max(N.z - 0.8, 0)`** (a sheen on calm stretches), all times `fr` and the
   sun colour and a scale. Diffuse `saturate(N . L) x scale x sun colour x W`.
9. **Foam.** Two foam samples (the tiled one pushed by the fine normal x 0.2,
   the wandering one by the coarse normal), summed, times
   - a shore band `1 - smoothstep(0, 2.5 (0.2 + 0.5 fr), D x (1 - V.z))`: the
     depth along the view, up to doubled when looking down;
   - a foam strength, `N.z`, and `1.1 - min(d / 150, 1)` (gone by 150 yd);
   and **added** to the colour.
10. **Edge (alpha).** `smoothstep(0, 1.2 (0.2 + 0.5 fr), D)`: the water fades
    in over its first 0.25 .. 0.85 yd of view depth.
11. **Fog**: the froxel volume (or the analytic fog volumes) over the result.

The low variant (2977220) has no scene colour at all: it is alpha-blended with
that edge alpha, its colour is the reflection desaturated 30 % / 70 % by fr
plus 0.2 grey, plus the highlight.

## Side by side

| | Forever (2977223) | Ours before (client-tweaks <= 1.00129) | Ours now |
|---|---|---|---|
| Waves | one 2-layer bump map, 4 samples; fine near (x 1.4), coarse far (x 2) (`0.2 + d/1000`); strength from the liquid's data: x 0.2, normalise, xy x 0.2, normalise (Water and Ocean alike) | procedural slope texture, 3 turned layers + a 211 yd roughness layer, summed; a player "Wave strength" slider, ocean 1.25 / lake 0.9 | same texture and layers as Forever's fine / coarse pairs (x 2 for a texture about half as steep as its bump pair: an estimate, its bump map is not in the root's name table); Forever's 0.2 / 0.2 chain for lakes and the sea; no slider (the CVar is still registered so an old options page does not error, and ignored) |
| Fresnel | `(1 - N.V)^2`, used as `0.1 + 0.5 fr` | Schlick `0.02 + 0.98 (1 - N.V)^5`, up to 0.8 / 0.9 | Forever's, from the surface normal (the half-strength copy for the camo fix went with the slider: the waves are calm now) |
| Reflection | 1-tap SSR at 128 yd, <= 60 deg from level, else sky colour; then 60 % water colour | 22-step SSR march, else the sky along the top of the screen; mirror-like | our march kept; Forever's angle limit and the 60 % lean to the water colour |
| Depth colour | depth texture -> shallow / deep colour and opacity (light data), lit by ambient + sun | `1 - exp(-thickness x 0.09 / 0.2)` -> shallow / deep colour, unlit, lerped over a tinted refraction | vertical depth -> shallow / deep colour at the light's opacity (0.5 / 0.75 -> 1); not multiplied by ambient + sun (below) |
| Refraction | screen push `0.1 k N.xy`, k from relative depth; dropped if in front | `slope x 45 px`, scaled by depth/1.5 and distance | Forever's |
| Sun | `pow 90` + calm sheen, times fr, x specular colour x 2.5 lake / 2 sea; diffuse on W x 0.5 lake / 1 sea | `pow 450 x 2.2`, pin-point sparkles | Forever's diffuse (0.5 / 1, on the sun colour: exact); highlight x 2.5 / 2 x 0.5 (its specular colour, cb1[5], is not ours to see; at full 2.5 the calm water blew out to a white disc in a daytime render, so the sea keeps our old level and the lake is 1.25 times it, as in the data) |
| Foam | foam texture added in the band `D (1 - V.z) < 2.5 (0.2 + 0.5 fr)`, to 150 yd | threshold on noise in a band `vertical < 0.4 / 0.8 yd`, pulsing, blended to light colour, to 90 yd | none, as in Forever's data (float 1 = 0 for Water and Ocean); Debug 2 still shows the band |
| Edge | alpha `smoothstep(0, 1.2 (0.2 + 0.5 fr), D)` | `vertical / 0.2 yd` | Forever's |
| Shallows | (2977220) normal bent back to flat over `D (1 - V.z) < 1 + fr` | full waves to the edge | Forever's fade, and also within the first 0.4 yd straight down (from a low camera the view depth over a gentle beach is long, and waves came back a hand's depth from the waterline); refraction push fades with it and never lands on dry ground |
| See-through shore | n/a (its own depth texture) | the client's own shallows let the beach show; ours painted water and wakes over it | the mask's alpha gathers the client's own blend alpha; where under 0.45 our water fades out and no waves or wakes run (the player sees beach there). If the client ever stops blending by alpha, the log says so and the fade is off |
| Ripples | GPU height-map sim, 2 cascades | analytic rings from unit movement | unchanged rings, but they die in the shallows (gone under 0.05 yd, full by 0.5 yd) and only where the water has fully faded in, so a wading or running unit's wake does not run up the beach |
| Fog | froxel / analytic fog | the world's linear fog, then far water back to the client's own | unchanged |
| Magma / slime | own textured family | the client's own, soft edge, dull glint | unchanged |

## Not ported, and why

- **The bump and foam textures themselves**: Blizzard's art; ours stays
  procedural.
- **The per-chunk depth texture**: we have no map depth per pixel; the
  vertical depth from the depth buffer stands in (`1 - exp(-depth x 0.25)`
  river, `x 0.12` ocean).
- **The ripple simulation**: our analytic rings do the same job for units.
- **Lighting the water colour by ambient + sun**: 3.3.5's light-band water
  colours already follow the time of day (the old client shows them as they
  are), so the multiply darkened them twice; rendered at night with Waves 2
  the water went near black. The sun's diffuse term on the colour is kept.
- **The second light on the reflection** and the vertex colour: 3.3.5 has
  no such inputs for us.
- **Forever's specular colour** (cb1[5].xyz): not visible from data; our
  highlight takes the sun colour x 0.5 in its place (see the Sun row).
