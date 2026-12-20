# Point lights: where the 3.3.5 client keeps them (RE notes)

Target: Wow.exe 3.3.5a build 12340 (`clients\centurion\Wow.exe`). Verified
statically with `reversing/peexplore.py` and by disassembling the client's own
vertex shaders (2026-12-19). Implementation: `src/lighting.cpp` ("point
lights"), `src/lighting_shaders.hlsl` (`PS_PointLights`).

## The route taken (since 2026-12-20): the scene's own light list

Like WoW Forever (`FOREVER_POINT_LIGHTS.md`): one list of every point light,
built once a frame from the engine's light data, each light identified by its
`CM2Light` address, whatever drew before our pass. Verified statically with
`reversing/peexplore.py`; offline test `scripts/pointlights_offline_test.bat`
builds these structures in memory and runs the real code over them.

### Where the engine keeps point lights

* **CM2Light** (ctor `0x00834A40`, at least 0x6C bytes):

  | off | meaning |
  |---|---|
  | +0x00 | owning CM2Scene (0 = not linked in any grid: map lights) |
  | +0x04 | scene frame stamp of its last update |
  | +0x08 | type: 1 = point (ctor default), else directional |
  | +0x0C | position, world |
  | +0x18 | position, view (written per lighting by 0x8350A0: +0x0C x [scene+0x84]) |
  | +0x24 | direction (directional; normalised by 0x834AE0) |
  | +0x30 / +0x3C / +0x48 | ambient / diffuse colour (rgb, intensity and model alpha folded in) / more |
  | +0x54 / +0x58 / +0x5C | attenuation constant / linear / quadratic: **0 / 0.7 / 0.03** from the ctor ([0x9E2EC0], [0x9F23C8]); nothing in the M2 code ever changes them |
  | +0x60 | visible (dword) |
  | +0x64 / +0x68 | prev-link (address of the pointer to it) / next |

* **CM2Scene** = the M2 manager `*0x00CD754C` (the map's own lighting code calls
  `0x81E400` with it at 0x7D50E3). +0x14 frame stamp; +0x20 list of
  non-point lights; **+0x24 the point-light grid**: 4096 list heads, 64 x 64,
  cell = floor(x / 20 yd) & 63, floor(y / 20 yd) & 63 (`[0xAF59D4]` = 0.05),
  allocated 0x4000 bytes on first link; +0x28 the active (posed + animated)
  model list, next at model+0x44 (PoseAll `0x81C9C0`); +0x84 world -> view.
* **Link** `0x834C70` (thiscall light): type 1 -> its grid cell's list, else
  the +0x20 list. **SetVisible** `0x8356F0` (thiscall light, bool): sets +0x60
  and links / unlinks (only when +0x00 is set). **SetPosition** `0x835690`.
* **Pick** `CM2Scene::SelectLights` `0x81E400` (thiscall scene, lighting):
  every +0x20 light, then the grid cells under the lighting's sphere; a light
  counts when +0x00 is 0 or its stamp equals the scene's, otherwise it is
  unlinked (SetVisible 0) there and then.
* **CM2Lighting** (one per lit object): +0x00 scene, +0x04 centre, +0x10
  radius, +0x54.. ambient, +0x60.. direct colour, +0x78 sun direction,
  **+0x84 up to 4 point lights, nearest first (+0x94 their distances), +0xA4
  count**. **AddLight** `0x834F60` (thiscall lighting, light; ret 4):
  directional lights add to ambient/direct, point lights are insertion-sorted.
  Call sites: 0x4E3B72, 0x4E3BA7, 0x7B172B, 0x7B3F48, 0x7B3FA4 (map lights of
  a map object's list), 0x7B7BE5, 0x7C3DC8, 0x7CFDA5, 0x7D50DE, 0x81E41B,
  0x81E556 (the pick), 0x9600C8.
* **Upload** `CShaderEffect` `0x873CA0` (lighting, ...): count -> [0xD43018];
  `0x872900` (out 0xD43098, count, lights, camera or 0) writes colour (+0x3C),
  position (+0x18, or (+0x0C - camera) x the gx view) and the coefficients
  into c17..c27, uploaded at 0x873E9B through the gx constant setter (vtable
  +0x118 = `0x6833E0`, shadow array 0xC5EFE8, 16 bytes a register).
* **Model lights**: the model light update `0x828A00` (called from the animate
  pass) walks `[model+0x1D0]`, one 0xD4-byte entry per M2 light block
  (ctor 0x8249xx: +0x64 = 1 has a light, **+0x68 = the CM2Light**), against
  the file's blocks `[geo+0x10C]` (count `[geo+0x108]`, geo = `[[model+0x2C]
  +0x150]`, the in-memory M2 header), positions them from their bones and
  stamps them (`[entry+0x6C]` = `[scene+0x14]`, 0x828B9C). Colour tracks are
  evaluated in `0x830401..` (ambient +0x10/+0x24, diffuse +0x38/+0x4C,
  visibility +0x88 of the 0x9C-byte M2Light). **The attenuation start / end
  tracks (+0x60 / +0x74) are never read by 3.3.5.**
* **Map lights**: `CMapLight` (pool 0xAEEDD4, ctor `0x7D9B10`, vtable
  0xA40650) holds a CM2Light at +0x58 with no scene, so it is in no grid; the
  map hands it to lit objects through AddLight (0x7B3F30 walks a map object's
  light list).
* M2 track in memory: values at +0x0C (count) / +0x10 (pointer to one
  {count, pointer} per sequence), all fixed up to pointers (the float track
  read `0x82B340` goes straight through them).

### How lighting.cpp collects them (`PlCollect`, once a frame)

* Walk the 4096 grid lists of `*0xCD754C`; take a light as the engine's pick
  does (+0x00 0 or the scene's stamp), type 1, visible, finite, not black.
* Walk the active model list; for every model with M2 light blocks, read each
  block's attenuation start / end (first key of the tracks) for the CM2Light
  at `[m+0x1D0] + i x 0xD4 + 0x68`.
* AddLight's call sites are ours: a light with no scene (a map light) added
  to a lighting of the world scene is copied (not stack temporaries).
* A light missing from a frame is held 3 frames with its last values.
* Range: the block's start / end; otherwise where the coefficients give 1 and
  10% (0 / 0.7 / 0.03 -> 1.35 .. 10 yd).
* Signatures checked at load: 0x81E400, 0x828A90, 0x81C9EA, 0x834F60 and
  each call site's target.

### The pass

`PS_PointLights` rebuilds the view position and normal from the INTZ depth
(the same helpers as the AO/shadow passes) and sums `colour x N.L x (1 -
smoothstep(start, end, d))` (N.L softened to 0.15..1, the rebuilt normal being
noisy at edges): full strength inside the start, nothing past the end, no
blow-up near the light (Forever's model/world light falloff). Blend
`DESTCOLOR, ONE`: `frame += frame x gain`. The frame colour stands in for the
surface colour; it is divided by what the sun and sky light it with (`ambient
+ 0.5 x direct` luminance, at least 0.25), so a torch lights the ground at
night about as much as an albedo-based renderer would.

Lights in view (128 at most, nearest first) are binned into 64-px screen tiles
on the CPU (D3D9 has no compute): a tile takes the lights whose sphere reaches
it on screen, nearest first, `[Lighting] PointLightMax` (32) at most. Tiles in
a row with the same lights share draws, 8 lights a draw (ps_3_0 cannot index
constant arrays), scissored to the tiles and their lights. Radius capped by
`PointLightRadius` (40 yd).

## Before 2026-12-20: the lights the game hands its shaders

v1 harvested the lights from the vertex-shader constants of each draw before
our pass (below). A light vanished in any frame where its model drew after the
pass or not at all, and the 1/(a + b d + c d^2) curve is steep near the light:
glowing shoulders flickered. Kept for reference.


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
  (The 4-light cap per object is CM2Lighting's own, +0x84..+0x93.)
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
