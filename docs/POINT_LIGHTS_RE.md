# Point lights: where the 3.3.5 client keeps them (RE notes)

Target: Wow.exe 3.3.5a build 12340 (`clients\centurion\Wow.exe`). Verified
statically with `reversing/peexplore.py` and by disassembling the client's own
vertex shaders (2026-12-19). Implementation: `src/lighting.cpp` ("point
lights"), `src/lighting_shaders.hlsl` (`PS_PointLights`).

## The route taken: the lights the game hands its shaders

The engine already does the hard part: it picks, per model and per building
batch, the point lights that reach it (from the M2 light blocks of nearby
models and the map's lights), animates them (the M2Light colour, intensity and
attenuation tracks, so torches flicker), and uploads them as **vertex shader
constants**. Collecting those uploads gives every light the game itself uses,
already evaluated for this frame, with no engine hook and no M2 parsing.

### The register layout (from the shader byte code)

The vertex shaders are in `common-2.MPQ` / `patch*.MPQ`:
`Shaders\Vertex\{vs_1_1,vs_2_0,vs_3_0}\<name>.bls`, each a set of permutations
(90 in `vs_2_0\Diffuse_T1.bls`). No constant table is kept, so the layout comes
from the disassembly (`D3DDisassemble` over each `0xFFFE0200`/`0xFFFE0300`
blob). The largest `Diffuse_T1` permutation (bones + normals + 4 lights):

```
dp4 r1.x .. r1.z            ; position, skinned by bone matrices c31[a0]..c33[a0] -> VIEW space
dp4 oPos.x..w, c2..c5, r1   ; projection columns
dp3 r0.x, -c12, n           ; sun: c12 direction (view), c10 colour, c11 ambient
add r3.xyz, -r1, c21        ; light 0..3 position (view space): c21..c24
dp3 r4, L, n / |L|          ; N.L per light
mul r2, d2*rsq, c26         ; linear term     (one light per component x..w)
mad r2, d2, c27, r2         ; quadratic term
add r2, r2, c25             ; constant term
rcp r4, r2                  ; 1 / (c25 + c26 d + c27 d^2)
mad r0.xyz, c17..c20, (N.L / atten), r0   ; colour c17..c20
mad oD0, c28, r0, c29       ; material diffuse / emissive
mad oFog, r1.z, c30.x, c30.y; fog from view depth
```

| registers | meaning |
|---|---|
| c2..c5 | projection, as columns (`oPos.x = dot(c2, viewPos)`) |
| c10 / c11 / c12 | sun colour / ambient / sun direction (view) |
| c17..c20 | point light 0..3 colour (rgb, intensity folded in) |
| c21..c24 | point light 0..3 position, the shader's view space |
| c25 / c26 / c27 | attenuation constant / linear / quadratic, one light per component |
| c28 / c29 | material diffuse / emissive |
| c30 | fog (scale, offset, power) |
| c31.. | bone matrices (3 rows each) |

`MapObjDiffuse_T1` (WMO / building batches) uses the **same** registers with
**2** lights (c17/c18, c21/c22, c25..c27 .xy). So M2 lights and the lights the
engine applies to buildings arrive through one path.

The `vs_3_0` permutations match the `vs_2_0` ones register for register
(`dp3_sat` / `mad_sat` instead of max/min clamps).

### How lighting.cpp collects them

* `CreateVertexShader` hook: `PlClassifyVs` walks the byte code tokens and
  counts the lights a shader reads (highest of c21..c24 read, and any of
  c25..c27). The client's shaders give 4 (models) or 2 (buildings); everything
  else 0.
* `SetVertexShaderConstantF` hook: c0..c27 are shadowed; an upload touching
  c17..c27 marks them dirty.
* `DrawPrimitive` / `DrawIndexedPrimitive` hooks: with a light-reading shader
  bound and dirty constants, its lights are added to the frame's list: slots
  with a zero colour or no falloff are skipped, duplicates (same position
  within 0.05 yd and same colour) merged, the draw's c2/c3/c5 kept with the
  light. Draws inside the game's shadow scene and our own pass are skipped.
* `Present` starts a new list, so the list at our pass (0x4F9138, after the
  opaque models) holds this frame's lights from every model and building drawn
  so far. Transparent models and particles drawn later still contribute their
  lights through any opaque model near them, which is where those lights land.
* At the pass, a light counts only when its draw's projection matches the world
  camera's (`c2.x ~ proj[0]`, `c3.y ~ proj[5]`, 2%): character portraits, the
  model preview and other cameras are left out. Its view position comes through
  the draw's own projection (`z = dot(c5, L)`, `x = (dot(c2, L) - p8 z) / p0`,
  same for y), so a view space with z the other way round still lands right
  (offline test).
* Radius: where `colour / (a + b d + c d^2)` falls to 2% of full, capped by
  `[Lighting] PointLightRadius` (40 yd). Nearest (distance minus radius) first,
  `PointLightMax` (32) at most, 8 per draw (ps_3_0 cannot index constant
  arrays without unrolled compare chains), each draw scissored to its lights'
  spheres on screen.

### The pass

`PS_PointLights` rebuilds the view position and normal from the INTZ depth
(the same helpers as the AO/shadow passes) and sums
`colour x N.L x 1/(a + b d + c d^2) x (1 - d^2/r^2)^2` (N.L softened to
0.15..1, the rebuilt normal being noisy at edges). Blend `DESTCOLOR, ONE`:
`frame += frame x gain`. The frame colour stands in for the surface colour; it
is divided by what the sun and sky light it with (`ambient + 0.5 x direct`
luminance, at least 0.25), so a torch lights the ground at night about as much
as an albedo-based renderer would. Models that the game already lights per
vertex get the light again per pixel on top (the strength slider covers it).

## Other sources looked at

* `MaxLights` CVar (`0x00A3F730`, "Max number of hardware lights", 1..4):
  setter at 0x78D6B0 stores `[0xCD7660]`, which nothing in `.text` reads. Dead.
* `mapObjLightLOD` (0x00A3F674, 0..2): registered at 0x78E588; not followed.
* RTTI names `CGxuLight`, `CLightList`, `CGxuLightLink`, `CMapLight`
  (0xAD98C4..0xAEE0D8): type descriptors only, no complete object locators or
  vtables reference them; no constructor to anchor on.
* The string ` A.\M2Light.cpp` at 0x00A45622 is a run of float constants that
  happens to read as text, not a source path.
* `Light.dbc` (`DBFilesClient\Light.dbc` 0x00A5D2B8) is the zone sky/ambient
  light table (areas, not point lights): not a point-light source.
* Particle emitters: see "Spell and fire light" below (2026-12-20).

## Not covered in v1 / to check in a client

* Shadows from point lights (not required).
* Lights from models drawn only after our pass with no opaque model in reach
  of them (a lone projectile over open terrain): the engine never uploads
  them, so there is nothing to collect.
* vs_1_1 shader permutations (very old cards) carry no instruction lengths;
  they are not classified, so no lights are collected there.

## Spell and fire light: glowing particles (2026-12-20)

A projectile (Wrath, Fireball) or a fire whose model has no light block gives
the engine nothing to upload, so the harvest above misses it. Verified
statically:

* `0x0097A580` CParticleEmitter2 draw (thiscall; stack: vertices, format,
  vertex count, index count; `ret 0x10`). It sets an identity world matrix
  (gx vtable +0xA4), hands gx the CPU vertex array through `0x00681B00`
  (pointer, format index), then draws (gx vtable +0xA8). So particle vertices
  are plain CPU memory in the game's camera-relative world frame.
* Callers: `0x008210EB` (the M2 scene's particle-batch pass, 0x821100) and
  `0x0097E8A8` (the emitter's own draw). Both are re-pointed to
  `EmitterDrawHook` in lighting.cpp.
* `0x00A2DA18` vertex format table, 16 bytes each: {elements, element count,
  stride, flags}. Flags 0x1 position (12), 0x8 normal (12), 0x10 colour
  (D3DCOLOR), 0x40 / 0x80 texcoord sets (8 each), laid out in that order.
  Format 8 = position, colour, uv (24 bytes); 7 = position, colour (16).

Each emitter call whose D3D draw blends additively (DESTBLEND ONE, SRC ONE or
SRCALPHA) becomes one light: brightness-weighted centre of its vertices (+ the
camera position when the view has no translation, as ReadCamNow), the
particles' hue, brightness 1 - exp(-glow) (x1.4, x SpellLightStrength),
radius 1.5 x spread + 3 yd (3..14), falloff 1 / (1 + q d^2) reaching 2% at the
radius. Emitters within 1.5 yd merge. Only the world camera (projection equal
to our last pass's) counts. Particles draw after our pass, so a frame uses the
previous frame's list, kept in the world-fixed frame. The same lights feed the
volumetric fog glow. Ini: [Lighting] SpellLights, SpellLightStrength; it
follows PointLights (the page's "Point lights" box already promises spells).
Not covered: ribbons (0x980B70) and alpha-blended (non-additive) effects.
