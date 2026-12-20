# The 3.3.5a sky: what sky.cpp relies on

Wow.exe 3.3.5a build 12340, read statically with `reversing/peexplore.py`
on 2026-12-19/20. "Verified" means read in the disassembly; "assumed" means the
standard layout, not yet confirmed in a running client (the log prints it).

## The world light block (0xD38B00)

`0x7ECEF0` is `mov eax, 0xD38B00; ret`. Everything the day/night system
computes per frame lives in this block. A scan of every imm32 in `.text` that
points into 0xD38B00..0xD38F80 (scratch script, one line per field) gives the
writers and readers below.

| Address | Offset | What | Status |
|---|---|---|---|
| 0xD38B18 | +0x018 | sky centre (world xyz); the dome and its bodies sit on it | verified (0x7EF161..: body = centre + unit dir * radius) |
| 0xD38B5C | +0x05C | the current skybox M2 (0 = none) | verified: 0x7F3553 `call 0x7F30C0(LightSkybox row)` -> stored at 0x7F3563 with `1.0` to +0x060; the row comes from LightSkybox.dbc (range check against 0xAF49A8 / 0xAF49A4, table 0xAF49B8) |
| 0xD38B60 | +0x060 | skybox weight (1.0 when set) | verified (same site); zeroed with +0x05C on unload (0x7F1DB0) |
| 0xD38B8C | +0x08C | the fog colour the world draws with | verified by atmosphere.cpp (0x781610 -> gx fog colour) |
| 0xD38B94 | +0x094 | fog end (yards) | verified by atmosphere.cpp |
| 0xD38BD4 | +0x0D4 | 18 LightIntBand colours (D3DCOLOR), then the float bands | block verified: 0x7F3583 memsets 0x9C bytes from here, 0x7F349F / 0x7F3574 fill it via 0x7ECD80 -> 0x7EBFF0; band 0 = ambient, 1 = direct (lighting.cpp's reads). Bands 2..10 = sky top, middle, band 1, band 2, smog, fog, (8), sun, sun halo: **assumed** (wowdev LightIntBand order) |
| 0xD38C1C | +0x11C | first float band (fog end family) | verified as a float (0x7F359D) |
| 0xD38D90 | +0x290 | the cloud object (DNClouds) | verified: 0x7F1010 `mov ecx, 0xD38D90; jmp 0x7EFD00` (update, from 0x7817BD); 0x7F1B10 (re)creates its two textures `DNClouds0` / `DNClouds1` with the generator callback 0x7ECE10 |
| 0xD38E20 / 24 | +0x320 / +0x324 | cloud textures | verified (freed in the teardown 0x7F1D30) |
| 0xD38E28 | +0x328 | the sun body: centre + dir * r | verified (0x7EF16B, in the celestial update 0x7EECC0) |
| 0xD38E48 | +0x348 | the moon body, built the same way | verified (0x7EF339..0x7EF377); it being the moon (not a second sun object) is **assumed** |
| 0xD38E68 | +0x368 | a third body of the same kind | seen, unused |

## Where the sky is drawn in a frame

The world orchestrator is `0x4F8EA0`. The parts that matter:

- the sky dome, its cloud layer and any skybox are drawn before the solid world.
  The exact call was not pinned down; what matters is that they never write
  depth, so at our pass the sky is exactly the pixels whose depth is still
  cleared (or past the far clip). atmosphere.cpp uses the same test.
- `0x4F911D` opaque M2s, `0x4F9130` spell decals, then **`0x4F9138`**, the frame
  hook shared by lighting.cpp, sky.cpp, atmosphere.cpp and materials.cpp.
- `0x4F9170` liquids, then particles.
- `0x4F9213` `call 0x7F0870`: after the world, the sun and moon glare: for the
  objects 0xD38EA8 and 0xD38F58, `0x7EF6E0` (the `SunGlare` CVar's lens glow)
  then `0x9AC400` (a textured glare). These draw over our sky, so the glare stays.
- The stars are NOT drawn there. They are an M2 (`Environments\Stars\stars.mdl`,
  loaded at 0x9ABB0A into the object at 0xD38AE4: +0 scene, +4 model, +0xB the
  alpha byte, 0..255) drawn by `0x9ABD50` (only when the byte is >= 2; it sets
  the model alpha to byte / 255) from the sky-dome routine at `0x7F0B43`, next to
  the sun/moon bodies (`0x9AC660` on 0xD38E28 / 0xD38E48 / 0xD38E68) and the dome
  (0xD38D4C, 0xD38D90). That routine skips them all when an M2 skybox
  (0xD38B5C) is at full blend (0xD38B60 >= 0.99). All of it is before the solid
  world with no depth, so our pass paints over the stock stars: sky.cpp draws
  its own star field, as bright as that alpha byte.

`0x7816F0` (from the world update 0x783394) is the per-frame light update:
`0x7F1070`, `0x7F3920`, `0x7F1010` (clouds), `0x7EEA80`, `0x7F16F0` (fog).

Strings: `DNClouds0`, `DNClouds1`, `SkyCloudLOD` (0x7F29DA), `SkySunGlare`,
`Textures\sunCenter.blp`, `Textures\sunGlare.blp`, `Textures\moon.blp`,
`Textures\moon02.blp`, `Textures\moonGlare.blp`, `DBFilesClient\LightSkybox.dbc`
(0x8BDFC0), `DBFilesClient\LightIntBand.dbc`.

## How sky.cpp uses it

One full-screen pass at 0x4F9138, chained after lighting's and before
atmosphere's (install order in AnimSpeedFix.cpp: Lighting, PostFx, Sky,
Atmosphere, Water, Materials). Sky pixels are repainted (the zone bands by
elevation, horizon = the fog colour; sun glow; sun and moon discs; two cloud
layers), so the stock dome and its flat clouds are covered. A skybox
(+0x05C set) is kept, glow only. Other pixels get aerial perspective toward the
same sky colour. Indoors (the player's outdoors flag) and in close fog (fog end
under ~60 yd: under water) the pass does nothing.

## Still to check in a real client

- The band order: the log line `bands amb .. dir .. top .. mid ..` (once per
  minute and on every skybox change) shows the colours; in Elwynn by day top
  should be the deepest blue, smog / fog the palest.
- The moon at 0xD38E48: at night our moon disc should sit where the game's
  was. If it is elsewhere, `[Sky] Discs = 0` hides both of ours.
- Whether the game draws its own sun disc after 0x4F9138 (then there are two
  suns; `Discs = 0` fixes that until it is confirmed).
- Zones that draw no sky (some instances): the pass relies on the outdoors flag;
  a void painted blue somewhere would need a check on the bands.

## Darker nights (sky.cpp, 2026-12-20)

Every path of the per-frame band fill (`0x7F3920`, from the light update
`0x7816F0`) ends at `0x7F333B call 0x7EE750`, which derives the world's draw
colours (0xD38C70..0xD38CB8) from the bands; the fog colour 0xD38B8C is band 8
(`0x7F171A mov eax, [0xD38BF4]`), read afterwards by `0x7F16F0`. sky.cpp takes
that call: it scales the bands for the night, then runs the stock derive.

- Time of day: `0xD38B04`, a float 0..1 (`* 2880.0` at 0x7F3314 = half-minutes).
- Current map: `0xADFBC4` (0x781726 compares it with 530).
- Night share: dusk 20:00 -> 23:00, full to 03:00, gone by 06:00; times the
  eased player-outdoors flag; only on `[Sky] NightMaps` (0, 1, 530, 571).
- Ambient and direct x (1 - 0.7 d), sky / fog / cloud / water bands
  x (1 - 0.55 d), sun and halo (9, 10) untouched; d = share x NightDarkness.
- If the bands were not refilled since our last write, the saved originals are
  used, so nothing compounds.
- postfx.cpp lowers auto exposure's ceiling toward 1 by the same share
  (Sky_NightDarkness), or the eye would adapt the night away.
