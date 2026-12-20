# Material lighting and normal maps (3.3.5a 12340): RE notes and plan

The WoW Forever parity item "per-pixel material lighting + normal maps". Phase 1 is
LIVE (client-tweaks 1.00105, patch-enUS-A 1.00424, 2026-12-20). Phase 2, texture
normal maps through a G-buffer, is LIVE too (client-tweaks 1.00109, stealth-glide
1.00075, patch-enUS-A 1.00426, 2026-12-20, commit b621c2c). Neither is tested in a
real client yet.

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
| `0x006A2C00` | **CGxDeviceD3d texture create**, thiscall(device, CGxTex*), ret 4; prologue `55 8B EC 83 EC 18 53 56 8B 75 08 57`. Calls IDirect3DDevice9::CreateTexture (vtable +0x5C at 0x6A2C83 / 0x6A2D20) and stores the texture at CGxTex+0x38. 7 call sites: 0x68F7E4, 0x68F92A, 0x68F979, 0x68F9D3, 0x6A309C, 0x6A3101, 0x6A3211 (phase 2 re-points all of them). |
| CGxTex | +0x24 format, +0x2C flags, +0x30 the upload callback's user argument (the CTexture for a BLP), +0x34 the callback (0x6A2D80 calls `[+0x34]([+0x30], ...)`), +0x38 the IDirect3DBaseTexture9. |
| CTexture | 0x170 bytes (allocated in 0x4B9604..), its path at **+0x6C** (MAX_PATH). Async load callback 0x4B7AA0. |
| `0x00424B50` / `0x00422530` / `0x00422910` | SFile open stdcall(archive 0, name, flags, HANDLE*) / read stdcall(h, buf, n, DWORD* read, 0, 0) (overlapped must be 0) / close stdcall(h). |
| `0x00AD8800` / `0x00AD8838` | The pixel / vertex shader profile name tables (ps_1_1, ps_1_4, ps_2_0, ps_3_0, ...). Which one a given card runs is chosen at run time; phase 2 patches ps_3_0 fully and gives ps_2_0 only the "unmapped" variant, and logs the counts. |

lighting.cpp already hooks CreateVertexShader and classifies the world vertex shaders
by their byte code (`ClassifyVs`, projection at c2 transposed or c4 rows). atmosphere.cpp
has a working shader byte-code patcher (`PatchVs` / `PatchPs`) that adds an output to the
game's own shaders and caches patched copies per original. Phase 2 reuses both.

## Phase 2: what shipped

`src/normalmaps.cpp` (with `PS_GenNormal` in materials_shaders.hlsl). It runs only while
the materials pass runs. It had its own box under Surface detail (`centurionNormalMaps`,
`[Materials] NormalMaps`) until 2026-12-20; now it is always on with Surface detail.

1. **Names.** The 7 call sites of the texture create (0x6A2C00) go through a hook that
   calls the original, then copies the owner CTexture's path (`[CGxTex+0x30]+0x6C`,
   only a printable path ending in `.blp`) onto the new Direct3D texture as private
   data. Render targets, fonts and the game's generated textures get no name.
2. **Maps.** At the first opaque world draw that uses a texture in s0, its map is made
   once and hung on the texture as IUnknown private data (it dies with the texture; a
   shared 1x1 sentinel marks "has none"):
   - `<path minus .blp>_n.blp` through SFile (patch MPQs included), BLP2 palette /
     DXT1 / DXT3 / DXT5 / A8R8G8B8. RG = the normal's x toward +u and y toward +v
     (DirectX-style green), A = gloss. DXT1 is re-blocked as DXT5 and an alpha-less
     map gets gloss 0.5;
   - else generated on the GPU from the diffuse, one pass per mip level into a 512 px
     scratch target, read back into a managed A8R8G8B8 texture (it survives a Reset):
     height = log luma, slope x GenStrength / 2^level, gloss from local contrast.
   At most GenPerFrame (4) maps a frame; a texture still waiting draws unmapped.
3. **The G-buffer.** An opaque world draw (no blending, z on, the world target with the
   INTZ depth of the same size, no multisampling, not lighting.cpp's own shadow work)
   runs with a patched copy of its pixel shader and RT1 = an A8R8G8B8 target of the
   world size, cleared at the first world draw after each Present:
   - *full* (ps_3_0, a plain texld from s0 off an input register, at most 3 samplers,
     s7 free, 4 temps free): `texld s7` at the diffuse's own coordinates, n.xy rebuilt
     with nz = sqrt(1 - x^2 - y^2) (at least 0.3), slope = -n.xy / nz turned onto the
     screen axes with the normalised `dsx` / `dsy` of the UV, `oC1 = (slope * 0.25 + 0.5,
     gloss, 1)`;
   - *zero* (everything else, or no map): `oC1 = 0`, so a nearer unmapped surface never
     shows a mapped one behind it.
   Constants come from the top free registers (c223 down; c31 down on ps_2_0); dcl/def
   go right after the version token, the new code right before the end token. Patched
   copies are cached per original (2048 slots, the original kept alive with a
   reference). COLORWRITEENABLE1 is set to 0xF where the card has independent write
   masks; without them, a draw whose mask lacks alpha is left alone.
4. **The pass.** materials.cpp binds the G-buffer at s2 (c9 = on, Bumps x MapStrength,
   MapFadeStart, 1/(MapFadeEnd - MapFadeStart)). A mapped pixel takes its bump slopes
   (in yards per pixel step) and roughness (1 - gloss) from it and fades over 80..250
   yd; an unmapped one keeps phase 1's screen-space detail. Then the world ends for the
   G-buffer (`NormalMaps_EndWorld`): liquids and particles never write it.

Terrain: see phase 3 (layered terrain shaders now take every layer's map).

ini (`[Materials]`): NormalMaps, NormalMapFiles, GenerateMaps, MapStrength 1, GenStrength
1.5, GenPerFrame 4, GenMaxSize 512, MapFadeStart 80, MapFadeEnd 250; Debug 4 shows the
G-buffer. Log lines start `[normalmaps`: one at install (names / game files on or OFF) and
one every 3600 frames with the counts (textures named, maps loaded / generated / none,
draws with and without a map, ps_3_0 / ps_2_0 shaders, patched full / zero, not
patchable).

Tests: `scripts\materials_offline_test.bat` now also builds
`scripts\normalmaps_offline_part.cpp`: 27 more checks (names, BLP loading, generation,
the patch on fxc-compiled ps_3_0 / ps_2_0 shaders, a wall drawn through the hook path
writing the G-buffer, the pass putting the texture's bumps on a flat grey wall, the zero
variant, Reset). All 38 pass, and `build.bat test` passes.

### What to look for in a client
- The log: `[normalmaps ...] installed: texture names on, game files on`, then the
  3600-frame counts. "patched full" well above 0 means models and buildings are mapped;
  if it stays 0 while "ps_2_0" climbs, the card runs the ps_2_0 shaders and only the
  screen-space detail shows.
- `[Materials] Debug = 4`: mapped surfaces show red/green slopes, unmapped ones stay
  black. Toggling the box should change stone walls and tree bark (bumps that hold their
  direction as the camera turns). Check terrain where layers blend (see above).
- A few frames of hitching when entering a new area are the map generation (4 a frame);
  GenPerFrame lower spreads it out.
- Anything black, missing or flickering on models with the box on and fine with it off
  is the shader patch: report the zone and the log counts.

## Phase 3: terrain, point lights, the pack (client-tweaks 1.00111, 2026-12-20)

1. **Every layer gets its map.** The *full* variant is now built per shader by tracking
   each register's "shadow": every plain `texld rX, vN, sK` (2D sampler K < 8, no
   modifiers) is a layer read; right before it the patch samples that layer's map at
   s(8+K) and puts (screen slope x, slope y, gloss, 1) into a shadow temp. `mov` and
   `lrp` carry the shadows along with the colours (the terrain shaders blend layers
   with an `lrp` chain on the alpha texture's weights), any other write drops it. The
   output is the shadow of the last layer blend, else of the s0 read, else of the
   first read. Temps come from above the shader's own; three constants from the top
   free ones; shaders with labels or calls get only the zero variant. On the 885
   ps_3_0 shaders in the game files: 860 patchable, 680 of them layered (terrain
   Terrain1..4 with 2-4 layers, MapObj composites).
   At the draw, each layer sampler's texture gets its map (or a flat 1x1 when that
   layer has none, while at least one layer has one); the map stage copies the layer
   stage's U/V addressing. Log counts gain "layered" (shaders / draws).
2. **Point lights and bounce light** (lighting.cpp passes 3 and 4) read the G-buffer at
   s7 with c53 = (on, Bumps x MapStrength, MapFadeStart, 1/range): `DetailNormal`
   rebuilds the two screen-axis tangents of the depth-reconstructed surface and tilts
   its normal by the map slopes (Mikkelsen surface gradient), fading with distance like
   the materials pass. Bumps now catch torchlight and the bounced light.
3. **The pack.** `scripts\make_normal_pack.py` makes `<name>_n.blp` for every terrain
   tileset texture in the stock + Centurion archives (optional HD / Alt World archives
   excluded): de-lit log luma (minus a periodic blur of 1/8 the size) as height, three
   scales, gloss from the `_s` texture's alpha where there is one, DXT5 with mips, at
   most 256 px (the native size of nearly all tilesets). 1779 maps, 114.5 MB:
   `patch-P.MPQ`, served as `downloads/patches/normal-maps.zip` + `.version` 1.00000,
   launcher FileMap key `normal-maps` (tc-lplus ada72af100; needs a launcher release).
   The loader also tries `Foo_n.blp` for `Foo_s.blp` (terrain draws the specular twin).
   Each map ends with a 24-byte trailer `CNM1`, source w/h, check level w/h, CRC-32 of
   that level's DXT blocks for the diffuse and its `_s` twin; the loader rejects a map
   whose texture is bigger than its source or whose CRC differs (HD Textures, Alt
   World), logs it and generates one on the GPU instead. Rebuild after art changes:
   `python scripts\make_normal_pack.py` (about 90 s), then upload and bump the version.

Tests: materials_offline_test adds the layered shader (weight 0 / 1 / half moves the
slope between the two layer maps) and the trailer (match, other CRC, `_s` CRC, bigger
texture, no trailer); pointlights_offline_test checks a map tilting the lit side of a
flat floor. All pass, and `build.bat test` passes.

### What to look for in a client (phase 3)
- Log counts: "layered" shaders and draws above 0 once you stand on terrain.
- Terrain with the box on: cobblestone, rock and dirt should show bumps that follow the
  painted layers across blends, not one layer's pattern everywhere. `Debug = 4` shows
  terrain in red/green now.
- At night or in a dungeon, torches and lanterns should rake across the bumps.
- With the Normal Maps pack installed: "maps loaded" rises instead of "generated" on
  terrain; with HD Textures or Alt World on, `<name>_n.blp was made for another <name>.blp ... generated instead` lines (20 at most)
  for the replaced textures are expected.
- Black or striped terrain chunks with the box on are the layered patch: report the
  zone and the counts.

### Left for later
- Real artist-made maps would beat the generated pack; the trailer lets them replace
  any file one by one.
- Models and WMOs in the pack (only tilesets now; the GPU makes the rest).
