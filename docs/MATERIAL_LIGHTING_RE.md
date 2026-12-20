# Material lighting and normal maps (3.3.5a 12340): RE notes and plan

The WoW Forever parity item "per-pixel material lighting + normal maps". Phase 1 is
LIVE (client-tweaks 1.00105, patch-enUS-A 1.00424, 2026-12-20). Phase 2 is planned
below and not built yet.

## Phase 1: what shipped

`src/materials.cpp` + `src/materials_shaders.hlsl` run one full-screen pass per frame.
It goes after the solid world (terrain, WMOs, opaque M2s) and before lighting.cpp's
occlusion and shadow pass, the water and the particles:

1. **Normals.** The geometric normal comes from the INTZ depth (lighting.cpp's readable
   depth). Each screen axis uses the one-sided neighbour with the smaller depth step,
   so silhouettes never mix two surfaces.
2. **Height from luma.** `h = BumpScale * Bumps * log(luma)` of the frame's own colour,
   taken from a StretchRect copy of the viewport. The log turns the game's smooth
   lighting multiplier into an offset that the gradient drops. What is left is the
   texture's own detail.
3. **Bumped normal.** Mikkelsen surface-gradient bump mapping, with the screen-space
   position steps standing in for the surface derivatives. Heights are in yards, so
   the bumps keep their size at any resolution and distance. The tilt is capped at
   about 56 degrees.
4. **Diffuse.** The pixel is scaled by `(amb + dir N'.L) / (amb + dir N.L)`. The game's
   own smooth per-vertex lighting is kept and only the detail's own light and shade is
   added. A flat texture is left exactly as it was (offline test).
5. **Specular.** Normalised Blinn-Phong with Schlick Fresnel (F0 0.04), in the direct
   light's colour. The exponent runs 64..8 from the detail's local contrast in log luma
   (a busy texture is rough).
6. **Fade.** Everything fades out between 40 and 120 yd, where a pixel covers many
   texels and the detail would only shimmer.

The light is the sun or moon outdoors while it is up: `[0xCE04A8]+0x7C`, unsteepened,
in the colours at 0xD38BD4 / 0xD38BD8. Indoors and at night it turns into a soft light
from straight above (half the ambient colour, a quarter of the sheen).

Because the pass runs before lighting.cpp's pass, the shadows and occlusion darken the
sheen with everything else. The pass chains onto the 0x4F9138 frame hook ahead of
whatever is there (lighting, sky, atmosphere), so per frame the order is: materials,
lighting, then the others.

Switches: `centurionMaterials` (box), `centurionMaterialBumps`, `centurionMaterialShine`
(0..2 sliders), under `centurionGraphics`. They sit on Centurion Graphics > Lighting >
Surfaces, because the World page is full. The ini section is `[Materials]`, which also
holds BumpScale, RoughScale, MaxGain, FadeStart/End, Debug 1/2/3 (bumped normal /
sheen / roughness) and Hooks.

Tests: `scripts\materials_offline_test.bat` (12 checks on a real D3D9 device) and
`build.bat test`.

### How phase 1 differs from the brief, and why

The brief asked for detail generated **at load time** from the diffuse textures. Phase 1
does height-from-luma in **screen space** on the frame's colour instead. That needs no
texture or shader of the game's to change, and it costs one pass.

The price:
- The lit colour carries some lighting. The log luma removes smooth lighting, but a
  sharp lighting edge (a baked WMO vertex-colour step, a projected texture) can emboss
  slightly.
- The detail is taken at screen resolution, so distant detail is faded out instead of
  mip-filtered.

Load-time generation belongs to the phase-2 texture hook below. It is the same hook
that loads real normal maps, and the screen-space pass then becomes its fallback.

## Wow.exe addresses (read statically 2026-12-20 with reversing/peexplore.py)

| Address | What it is |
|---|---|
| `0x004B9760` | **TextureCreate(name, ...)**, the generic texture loader. It asserts on a NULL or empty name (strings 0x9E9FF0, 0x9F13FC, 0x9F13F4). 67 direct callers: UI, M2 (CM2Shared texture setup), WMO, terrain, weather. This is the hook point for `_n.blp`. |
| `0x004B9550` | Solid-colour texture (`push &rgba, push 0`). The terrain loader falls back to it (black, alpha 255) when a specular map is wanted but disabled. |
| `0x004B5600`.. | Texture-type check by extension (`.blp` 0x9F1018, `.BLP` 0x9F10DC, a 4-character suffix compare). |
| `0x007D6980` | **Terrain tileset texture load** (thiscall, 2 args). If `[0xCE049D]` (the `specular` CVar's byte, see below) is set, the MTXF flag bit 0 for this texture is clear, and the gx caps allow it (`[gx]->0x532AF0` +0x5C / +0xB4 / +0xC4), it copies the name, cuts it at the last `.` (0x76E720), appends `_s.blp` (0xA40540) and loads that through 0x7D9990. Otherwise it loads the plain name. **The client already has a "sibling texture next to the BLP" convention for terrain specular**; `_n.blp` can follow the same pattern. |
| `0x007D9990` | Terrain texture create (wraps 0x4B9760 with terrain flags). Callers: 0x7B1B3A, 0x7D6A30/6A7C, 0x7D7774/7784. |
| `0x0078E560` | Registers the `specular` CVar (0xA3F69C). Messages at 0xA3F0A8..0xA3F0F8 ("Specular enabled on restart", "Requires pixel shaders"). |
| `0x00A3FED4` / `0x00A3FE7C` | `MapObjSpecular` / `MapObjUSpecular`: the WMO effect names for the stock specular WMO shaders (shader 1 / unlit in WMO MOMT). |
| `0x00A2DBA8` | `%s\%s\%s.bls` (pushed at 0x6849AF): the shader loader's path (`Shaders\Vertex|Pixel\<profile>\<name>.bls`). |
| `0x00A4D638` | `Shaders\Effects\%s` (the .wfx effect files: Particle, Model2, MapObj, ...). |

lighting.cpp already hooks CreateVertexShader and classifies the world vertex shaders
by their byte code (`ClassifyVs`, projection at c2 transposed or c4 rows). atmosphere.cpp
has a working shader byte-code patcher (`PatchVs` / `PatchPs`) that adds an output to the
game's own shaders and caches patched copies per original. Phase 2 reuses both.

## Phase 2 plan: real per-asset normal maps

### Asset convention
- `<texture>_n.blp` sits next to the diffuse BLP, e.g. `Tileset\Elwynn\ElwynnGrassBase_n.blp`
  or `Creature\Murloc\MurlocSkin_n.blp`. It is DXT5: RG = tangent-space normal XY
  (Z rebuilt), A = gloss (1 = mirror), B = height (optional, for parallax later).
- The maps ship as their own MPQ, `patch-enUS-N`, as an optional launcher pack
  (bestEffort, like the HD packs). A client without the pack falls back to the
  generated detail.

### Loader (texture side)
1. Detour `TextureCreate` 0x4B9760. For world paths (`World\`, `Tileset\`,
   `Creature\`, `Character\`, `Item\`; never `Interface\` or `Spells\`), probe the MPQs once for
   `_n.blp` (SFileOpenFile existence, with a per-name cache including misses), and
   create the normal map through the same function. Then map the diffuse's
   IDirect3DTexture9 to the normal map's IDirect3DTexture9. The CGxTex to D3D texture
   offset still needs reading: CGxTex is created in the D3D backend 0x6A....; read it
   from the backend's SetTexture path.
2. **Load-time generation** (the brief's phase-1 ask, done properly here). When no `_n`
   exists, build one from the diffuse at load: lock mip 0 (DXT decode), take a Sobel
   gradient of log luma into RG, and set gloss from the local contrast. It goes into a
   managed A8R8G8B8 texture with mips. Cache it in memory by name. A one-time
   per-texture cost spread over loading screens.

### Shader side (G-buffer route, recommended)
1. During world draws, bind a second render target (MRT RT1, A2R10G10B10 or
   A8R8G8B8 = view-space normal + gloss) next to the frame.
2. Patch the game's world pixel shaders with the existing byte-code patcher:
   - the stock M2 / WMO / terrain ps_2_0 / ps_3_0 shaders are listed by ClassifyVs's
     companions;
   - append a sample of the normal map at a free sampler (s7), applied with a
     derivative-based cotangent frame (Schüler, "normal mapping without precomputed
     tangents": ddx/ddy of view position and UV), so no vertex tangents are needed;
   - write `oC1 = (N, gloss)`.
3. Patch the vertex shaders to pass the view-space position and normal in a spare
   texcoord (as the soft-particle patch already does with oT7). M2 and WMO vertices
   have normals; terrain has MCNR.
4. At each world draw, lighting.cpp's DrawIndexedPrimitive hook sets s7 to the normal
   map of whatever sits in s0 (the map from step 1), or a flat 1x1 normal.
5. materials.cpp then reads real normals and gloss from RT1 instead of rebuilding them
   from depth and luma. The diffuse ratio, specular and fade stay as they are. Point
   lights (lighting.cpp pass 3) and the bounce light can read the same RT1.

The alternative, a forward route that swaps every world pixel shader for one that does
all the lighting itself, was rejected: it duplicates the game's fog, vertex colour and
texture-combiner permutations, and those break across the .bls variants.

### Risks to check first
- MRT with the game's own render states: alpha-blended and alpha-tested draws must
  not write RT1, or must write it masked (D3DRS_COLORWRITEENABLE1 = 0 for blended
  draws).
- Render scale (renderscale.cpp) swaps the world targets. RT1 must follow the scaled
  size.
- Shader model 2 cards: no MRT for ps_2_0 with oC1 on some drivers. Keep the phase-1
  path as the fallback, chosen per device caps (NumSimultaneousRTs >= 2).

### Size
- Loader and load-time generation: about one session.
- G-buffer patch and binding: one to two sessions.
- Authoring real `_n` maps is art work outside the DLL. A batch generator (Python,
  height from luma plus a hand-tuned strength per tileset) can seed the pack.
