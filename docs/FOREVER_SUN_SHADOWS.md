# WoW Forever sun light and shadows, read from its shaders

Studied 2026-12-20 from Forever build 1.60.1.71542. Its Wow.exe is encrypted on
disk, so this comes from its shaders: CASC -> GXSH blocks -> D3DDisassemble
(tooling and all 11,056 SM5 variants in `wow/tools/forevershaders/dx50`).
FileDataIDs below are the shader files; `_NNN` is the variant.

Compared against clientedits `c9bc904` (`src/lighting.cpp`,
`src/lighting_shaders.hlsl`). Point lights are in
[FOREVER_POINT_LIGHTS.md](FOREVER_POINT_LIGHTS.md), water in
[FOREVER_WATER.md](FOREVER_WATER.md).

## The shaders

| FDID | What it is |
|---|---|
| 2977240 | Deferred **sun shadow mask**: full-screen pass, writes R = sun visibility, G = a pass-through term (t2, likely AO), B = the surface's exterior weight |
| 2977048 and ~20 sibling families (2977044..2977158, 5221412-14, 6100113, ...) | Forward model/world pixel shaders. Opaque variants read the mask; forward variants (e.g. 2977048_239, transparent, alpha-to-coverage) sample the shadow map themselves with 5 taps |

Comparison sampler (`mode_comparison`) on a `Texture2DArray`: one array slice
per cascade, hardware 2x2 PCF on every tap (`sample_c_lz`).

## How Forever shadows the sun

Constants are in the 2977240 numbering (CB1); the forward shaders have the same
layout in CB9.

**Two techniques, picked by flags.**

1. **Cascaded shadow maps** (`cb[142].y`): up to **4 cascades**, chosen by view
   depth against each cascade's split (`cb[5/11/17/23].x`). Per cascade 6 float4:
   a 4x4 light matrix, a valid UV rectangle, and (split, depth range).
2. **Virtual shadow maps** (`cb[142].z`): clipmap levels (`cb[136].x` of them),
   level = log2(view depth / (pages x 0.25)). A `uint` page table per level
   (t6, bits 2|4 = resident, 7-bit page x/y at bits 11 and 4) points into a
   physical page atlas (t5). This is the top quality: sharp shadows at any range.

**Filter.**

- CSM: tap count from `cb[145].x`: **1** (one hardware 2x2 PCF), **5** (centre plus 4
  offsets), or **32** (fixed Poisson disc in `cb[30..45]`, scaled by
  4 / (cascade + 1), so the kernel narrows in texels on farther cascades). No
  per-pixel rotation and **no PCSS** (no blocker search, no contact hardening).
- VSM: up to **16 Poisson taps** (table in the immediate constant buffer), turned
  per pixel by a hash (127.1, 311.7, 43758.5), radius 0.08 x 2^level; when
  blending into the next level, the radius grows with the blend.
- Forward (transparent) shaders: always 5 taps, CSM or VSM.

**Bias.**

- Normal offset in world units: `p += N x 0.1 x (1 - |N.L| + 0.1 x viewZ)`. Grows at
  grazing angles and with distance.
- Constant depth bias per cascade, in yards of light depth: **0.05, 0.3, 0.4, 1.0**
  (divided by 2 x the cascade's depth range), plus 0.05 for the interior cascade.
  VSM: 1e-6 x 2^level.

**Transitions.**

- Cascade blend: only over the **last 5 %** of a cascade's range
  (`t = sat(z / split)`, blend when t > 0.95, weight x 20).
- Edge fade: a cascade's result fades to lit within 10 % of its UV rectangle and
  of its depth range (x 10).
- VSM: blends into the next level over the last 30 % (fraction 0.7..1.0) of a level.

**Interiors.** Not switched off. The surface's exterior weight (normal-buffer
alpha in the deferred path, `v3.w` = interior weight in forward) picks the light:
a fully interior surface (weight 0) uses **one extra cascade rendered for the
interior** (the last array slice, flag `cb[46].y`), an exterior one the normal
cascades, and anything between is a lerp of the two. Ambient and direct colours
lerp the same way between the outdoor (Light.dbc) and interior colours.

**Cloud shadows.** After the map: three world-projected textures (t7, t8, t9,
from world x/y, each with its own scale, scroll and strength in `cb2[2..4]`),
summed and saturated: visibility x= 1 - clouds.

**Sun fade.** The map result is multiplied by `cb[142].x` (0 = no direct sun, e.g.
night or a time-of-day fade).

**Unused for shadows:** there is no screen-space contact-shadow march in the mask
shader. The `cb[144].y` branch reads a ready screen shadow texture (t3) instead
of the map: most likely the ray-traced shadows removed on 1 October.

## How Forever lights a pixel (the sun part)

From the forward model shader (2977048_239), opaque variants read the same terms
from the mask:

```
ambient = lerp(Light.dbc ambient, interior ambient, interiorWeight)
direct  = lerp(Light.dbc direct,  interior direct,  interiorWeight)
light   = saturate(pointLights + ambient
                   + direct x saturate(N.-sunDir) x shadow x sunSphereFade)
colour  = albedo x vertexColour x light (+ emissive)
unlit materials: light = 0.7 + 0.3 x shadow
```

- Still **WoW's classic model**: per-channel ambient + Lambert direct, clamped to
  1, no PBR and no sun specular. N is the interpolated (smooth) vertex/normal-map
  normal.
- **Shadow removes the direct term per colour channel**, so shade takes the
  *ambient* hue (bluish shade under an orange sun).
- `sunSphereFade`: direct light fades out with distance from a point (`cb8[4..5]`).
- A second directional light (`cb7`, exterior only, x (1 - interiorWeight)^2): a
  front or back (wrap-through) light added after the clamp; likely a rim or
  moon light.
- Fog: a froxel volume (t16, log-ish depth slices) applies in-scatter and
  transmittance at the end.

## Parity: theirs vs ours

| Area | Forever | Ours (lighting.cpp) | Gap |
|---|---|---|---|
| Technique | 4 cascades, or virtual shadow maps at top quality | 2 cascades to 150/180 yd + far terrain map to 500/900 yd (Ultra: models in view too) | **VSM-class range and sharpness missing.** More cascades are the D3D9-feasible step |
| Filter | Hardware PCF, 1 / 5 / 32 fixed Poisson taps; VSM 16 rotated taps | 3x3 tent (Low); PCSS blocker search + rotated disc (High/Ultra) | None: ours is softer and contact-hardening, beyond theirs |
| Normal offset | 0.1 yd x (1 - abs(N.L) + 0.1 x viewZ) | 1.5 texels along N, plus slope bias | Small: ours ignores the angle to the sun |
| Depth bias | 0.05 / 0.3 / 0.4 / 1.0 yd per cascade | Per-cascade bias + receiver-plane tilt | None |
| Cascade blend | Last 5 % of a cascade | Last 60 % (`ShadowBlend`) + 10 % side band | Ours is wider, by choice (it hides the seam with 2 cascades) |
| Indoors | Own interior cascade; per-surface lerp by exterior weight | Off indoors (global switch) | **Gap**: no sun shadows in interiors; caves and open WMO courtyards flip all at once |
| Cloud shadows | 3 scrolling world-projected layers | None | **Gap** |
| Shade colour | Direct removed per channel: shade = ambient hue | Scalar luminance ratio on the lit colour: shade keeps the sun's hue | **Gap** (visible at dusk/dawn and in tinted zones) |
| Normal for N.L | Smooth vertex normal plus normal map | Rebuilt from depth, smoothed over a few yards; the G-buffer's texture bumps feed point lights and bounce light (passes 3, 4) but not the sun composite | **Small gap**: add the G-buffer bump to the composite's normal |
| Unlit materials | 0.7 + 0.3 x shadow | Darkened like lit ones from the depth normal | Minor |
| Transparent receivers | Own 5-tap lookup in forward shaders | None (composite only touches opaque depth) | Minor: glass, leaves, water surfaces get no sun shadow |
| Contact shadows | None | Screen-space march | Ours is extra |
| Sun fade | Multiplier for night / time of day | `cSun.w` strength | None |

## What closing the gaps would take

In order of value for cost:

1. **Shade colour** (S): in `PS_Composite`, compute the shadowed colour per
   channel: `(ambient + direct x N.L x vis) / (ambient + direct x N.L)` using the
   ambient and direct RGB (`kAmbientColor` / `kDirectColor`, 0xD38BD4 / 0xD38BD8)
   instead of the luminances lighting.cpp reduces them to today (line ~4393). Writes RGB to the multiply blend.
2. **Texture bumps in N.L** (S): `PS_Composite` takes the G-buffer bump
   (`sGbuf`, as passes 3 and 4 already do) on top of the smoothed depth normal.
3. **Cloud shadows** (M): one or more scrolling noise textures projected on world
   x/y, multiplied into `vis` in the composite; drive scroll from the sky's
   cloud speed and strength from weather (`sky.cpp`, `atmosphere.cpp`).
4. **Normal offset by angle** (S): `n x texel x (offset + k x (1 - N.L))`.
5. **Indoors** (M-L): needs a per-pixel interior weight (WMO interior flag at
   draw time into a G-buffer channel) plus a cascade for the interior. Until
   then the global switch stays.
6. **More cascades / VSM range** (L): 4 cascades ~2x apart (arrays sized [2] in
   lighting.cpp, atlas 2x2); a real virtual shadow map needs page residency,
   which D3D9 cannot do cheaply.

Not studied yet: Forever's SSAO (the mask's G channel comes from another pass)
and its GI.
