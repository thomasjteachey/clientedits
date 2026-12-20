# How WoW Forever lights the world with point lights

Studied 2026-12-20 from Forever's own shader files (build 1.60.1.71542, product
`wowf`), read out of its local CASC storage and disassembled with
d3dcompiler_47. The executable itself was not decompiled (its code section is
encrypted at rest). This page describes the technique in our own words; no
shader code is copied.

## Where the shaders are

- Forever loads shaders by FileDataID. Shader files have no names in the root
  file; they start with the magic `GXSH` (stored reversed, `HSXG`), then a
  platform tag: `DX50` (SM5, DXBC) or `DX60` (SM6, DXIL). 954 shader files:
  464 DX50, 485 DX60.
- Each file holds many variants, packed as a run of 16 KB zlib blocks; joined,
  they hold DXBC containers (reflection names stripped). The DX50 set
  disassembles to 11,056 unique variants.
- Tools (scratch, not in the repo): a ~200-line Python CASC reader (.build.info
  -> build config -> local .idx -> encoding -> root, BLTE N/Z/F), a header scan
  in disk order (4 min for 1.25M files), the block joiner and a ctypes call to
  D3DDisassemble.

## The design: one frame-wide light list, clustered

1. **One list of every light in view**, a GPU buffer of 192-byte records, up
   to 2048 a frame. A light is not tied to the draw that uses it.
2. **Clusters**: the view is cut into screen tiles x depth slices. Slices are
   spaced logarithmically: slice = log(viewZ / near) x slices / log(far/near).
3. **A compute pass builds the cluster lists every frame**: for each cluster,
   it walks the whole light list and keeps the lights whose sphere (centre +
   cull radius) touches the cluster's box; spot lights also get a cone test.
   Each cluster keeps **at most 32** lights, in list order; its slot in a uint
   buffer is 33 entries: the count, then up to 32 light indices.
4. **Every lit pixel shader** (models, buildings, terrain; 32 shader families
   read the lists) finds its cluster from screen position + depth and adds up
   only that cluster's lights. The volumetric fog pass reads the same lists.

So the cap is per cluster, not per frame, and every surface sees every light
near it, whatever order the objects were drawn in.

## The light record (byte offsets)

| Offset | Meaning |
|---|---|
| 64 | position, world space (xyz) |
| 80 | direction (spot lights) |
| 96 | colour at the far end (rgb) + far distance (w) |
| 112 | colour at the near end (rgb) + near distance (w) |
| 128 / 136 | spot cone cosine, cone softness, cone exponent |
| 132 | cull radius (cluster test) |
| 160 / 164 | more spot terms |
| 176 | type: 0 = simple point, 1 = model/world light with a colour ramp |
| 184 | flags: 4 = do not light surfaces; 2 = lights the fog |

## Falloff

- **Type 1** (what model and building lights become): colour =
  lerp(near colour, far colour, smoothstep(near distance, far distance, d)),
  times N.L (no wrap), times the spot term. Inside the near distance the light
  is full; it eases to the far colour (black for a lamp) at the far distance
  and never blows up near its centre. That matches the M2 light block's own
  attenuation start / end, used directly.
- **Type 0**: colour x N.L / (0.7 d + 0.03 d^2).

## What this means for our pass (lighting.cpp pass 3)

| | Forever | Ours (client-tweaks 1.00125) |
|---|---|---|
| Light source | all lights in view, one list | lights the engine uploads to each draw (c17..c27), harvested per draw |
| Stability | list built from the scene, not from draw order | rebuilt from whatever drew before our pass; an object drawn after the pass, or culled, drops its light that frame |
| Cap | 32 per cluster | 32 per frame, nearest first |
| Falloff | start/end smoothstep from the light's own data | the engine's per-vertex 1/(a + b d + c d^2), windowed to 2% at the radius |

The likely flicker on glowing shoulders: the same light is harvested from
some frames' draws and not others (draw order, the pass running before the
character draws, the per-frame cap), and the 1/(a+bd+cd^2) curve is steep
close to the light. Forever's way avoids both: lights come from the scene,
not from draws, and the falloff is flat near the light.

## Ported (2026-12-20, client-tweaks)

- Lights come from the scene: the M2 scene's light grid (models' M2 light
  blocks) plus map lights caught at AddLight, one list a frame, each light
  identified by its CM2Light (`POINT_LIGHTS_RE.md`, "Scene lights").
- Falloff: full to the attenuation start, smoothstep to 0 at the end, from the
  M2 light block's own start / end tracks (which 3.3.5 never used).
- Cap per screen tile (64 px, 32 lights, CPU-binned; no depth slices), not
  per frame.
