# Ground-target reticle (spell "shadow") — Wow.exe 3.3.5a 12340

Read statically 2026-12-04 for the Snowball skillshot arrow (`src/skillshot.cpp`).
Not yet seen running in a client.

## Textures
- World init loop `0x4FAE35`..`0x4FAE78`: `TextureCreate 0x4B9760(name, flags, &status, 1)`
  (cdecl) for the two names in the table at `0xAC799C`:
  `Interface\SpellShadow\Spell-Shadow-Acceptable.blp` → `[0xB74350]`,
  `...-Unacceptable.blp` → `[0xB74354]`. Stock: 256² DXT3 green circle; patch-T carries a
  1024² DXT5 one.
- World teardown loop `0x4FA3D0`: `HandleClose 0x47BF30(h)` on both, then zeroes them.
- `0x4B6CB0(h, 0, 0)` → `CGxTex*` (0 while not loaded).

## Per-frame state (`0x4F66C0`, runs while a ground-target cast is pending)
- `[0xD3F4E4]` pending cast object: `+0x20` spell id, `+0x10/+0x14` caster guid
  (`0x8019C0` looks both up). `0x7FD620` = "is one pending".
- Cursor point → `[0xB74380]` x, y, z (`0x7FD7B0` also copies it to `0xD3F578`).
- `[0xAC79A4]` = 0 in range, 1 out of range (red), 3 hidden (from `0x803EE0`).
- `[0xB74370]` = radius from the spell's EffectRadiusIndex (`0x8019C0`); 0 → 1.3889.

## Draw (`0x4F8A40` DrawSpellShadow, cdecl(pass), from `0x4F9130` and `0x4F91CC`, only while `[0xAC79A4] < 2`)
- Box (CAaBox: min xyz, max xyz) = cursor ± radius in x/y, ± 2 yd in z.
- `CGxDevice::RsSet 0x685F50` (thiscall on `[0xC5DF88]`): state `0x15` = stage-0 texture,
  `0x16` = stage-1 (`0x7E2C60` = the generated height-fade texture `[0xD38040]`).
- `0x4F8CEB: call 0x7E4370(box*, color*, extra*=0, 0.5f, pass, 5, 0.4f)` — 7 args, cdecl.

## Terrain decal `0x7E4370` (8 callers; generic)
- `0x7E2D60(&stage0, &stage1, box, extra, f, 0)` builds both texture matrices
  (row vectors, D3D style; translation in elements 12..14):
  - stage 0: `T(camOrigin - centre) · S(1/dx, 1/dy, …) · Rz(-π/2)` (`0x4C3460`), then
    `this = this · extra` (`0x4C2370` → `0x4C1F00` out = a·b) when extra ≠ 0, then
    `+0.5` on u and v. So `extra` acts in centred, normalised texture space.
  - stage 1: z over the box height → the fade texture.
  - camOrigin = `[[0xB7436C]+0x7E20]+8` (`0x4F6650`): input positions are
    camera-relative, but the linear part has world axes.
- `0x616A30(stage, matrix*)` sets them, `0x7E3E80` draws the terrain chunks under the box.

## How the arrow uses it
Re-points `0x4FAE59` (also create the arrow textures), `0x4FA3DB` (also release them) and
`0x4F8CEB` (for listed spells: arrow texture, square box on the arrow's midpoint, and an
`extra` matrix = inverse(A's xy part) · G, with A read back from `0x7E2D60` for that box).
Geometry and its offline test: `src/skillshot_math.h`.
