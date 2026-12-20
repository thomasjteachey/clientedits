# WoW Forever rendering parity: where the 3.3.5 client stands

Audited 2026-12-20 against clientedits `44204a6` (client-tweaks 1.00094, patch-enUS-A 1.00414).

## Read this first

- **"Live" means published, not proven.** Almost none of it has been checked in a
  real client. A client test pass is worth more than any new feature below.
- **Sky and per-pixel material lighting are not in the build.** Both sessions were
  interrupted before committing anything. Send "continue" in each to resume.
- **The Forever feature list comes from fan guides and an addon page**, not Blizzard
  (no Forever client is installed here). The guides disagree on names and levels.

## Status by feature

LIVE = in the published DLL. STOCK = the 3.3.5 client already does it.
STALLED = a session exists, nothing committed. MISSING = not started.

| Area | WoW Forever | Ours | Status |
|---|---|---|---|
| Modern / Classic switch | Experience preset | `centurionGraphics` master switch | LIVE |
| Global illumination ("Secondary Lighting") | Fair to Ultra, custom ray/probe tracer | Ambient comes from the zone only; no bounce light | MISSING |
| Sun shadows | Low to Ultra High, terrain shadows | 2 cascades (2048, split 40 yd), ends at 150 yd, 3x3 PCF, off indoors | LIVE, short of parity |
| Soft shadows, quality levels | Quality levels | Fixed filter; on/off only | MISSING |
| Contact shadows | (not named) | Screen-space march | LIVE |
| Ambient occlusion | SSAO levels | Half-res hemisphere SSAO, on/off | LIVE |
| Ray-traced shadows | Removed from Forever (1 Oct) | none | no gap |
| Point lights | Part of the lighting model | Per pixel, from the game's M2/WMO lights, max 32, no shadows | LIVE |
| Material shading, normal maps | PBR named only for water | Stock shaders | STALLED |
| Water | New shader: movement, look, reflection ("PBR Liquid Detail") | Refraction, depth colour, SSR, foam, glint | LIVE (above water) |
| Underwater view, wakes, ripples | Part of the water look (not confirmed) | Underwater view (surface from below, caustics, depth haze), ripples and wakes from units | LIVE |
| Magma and slime | New liquid shading (not confirmed) | Stock look + soft edge and glint | LIVE, minimal |
| Sky and clouds | New atmosphere | Stock | STALLED |
| Height fog | Volumetric fog family | Exponential height fog | LIVE |
| Volumetric fog ("Compute Effects") | Good to Ultra, reacts to weather | Half-res march through the sun shadow atlas, point-light glow (`centurionVolumetrics`); no weather reaction | LIVE |
| God rays | Yes | Sun shafts from the same march | LIVE |
| Soft particles ("Depth Effects") | Yes | Particle and ribbon passes | LIVE |
| Particle density | Slider | `particleDensity` | STOCK |
| Spell density | Hides others' effects | none | MISSING (gameplay, not rendering) |
| Projected textures | On/off | `projectedTextures` | STOCK |
| Weather | More and better rain, density | `weatherDensity`, stock particles, dry surfaces | MISSING |
| Bloom | On, with user multiplier | Dual-filter bloom + strength | LIVE |
| Tone mapping, grading, exposure | Part of the look | Filmic curve, zone split toning, auto exposure | LIVE |
| Sharpening | Image-based sharpening | Clamped unsharp mask + strength | LIVE |
| Brightness / contrast | Sliders | Two sliders in the grading draw (client-tweaks 1.00096) | LIVE |
| Anti-aliasing | FXAA / CMAA2 family, MSAA | Our edge AA (MSAA must be off with our effects) | LIVE |
| Texture filtering | Up to 16x anisotropic | `textureFilteringMode` | STOCK |
| View distance | Long | 2500 yd (stock 1583) | LIVE |
| Ground clutter, object/LOD detail | Much higher density and range | Density 256, grass 300 yd, detail 300 % (1.00095, `docs/GROUND_DETAIL_RE.md`) | LIVE |
| Outline mode | Outlines units/objects | Target and mouseover, visible parts only (1.00100, `docs/OUTLINE_RE.md`); objects not | LIVE |
| Render scale, resampling | Percentage, FSR 1.0 (no DLSS) | Native resolution only; plan in `docs/RENDER_SCALE_PLAN.md` | PLANNED |
| HDR output | Native, off by default, console only | 8-bit D3D9 output | MISSING |
| Depth of field, motion blur | Not found in any source | none | no gap |
| HD character models, textures | HD/SD switch | asset conversion, out of scope | excluded |

## The gaps, how to close them, and size

| Gap | Approach in this DLL | Size | Build it? |
|---|---|---|---|
| Bounce light (GI) | Screen-space GI pass in `lighting.cpp`: sample lit neighbours from a frame copy with the INTZ depth, add to the ambient term, temporal or wide blur. True probe GI needs world data we do not have. | L | Yes, screen-space only |
| Shadow range and softness | Third cascade or a cheap terrain-only far cascade; wider PCF / PCSS-style penumbra; Low/High/Ultra quality CVar over map size, samples, distance | M | Yes |
| Volumetric fog + god rays | Half-res ray march through the existing sun shadow atlas in `atmosphere.cpp`, plus point lights as fog glow; god rays fall out of it | M | Yes |
| Weather | RE the weather renderer; denser streaked rain/snow (soft-particle path), splashes, wet darkening and reflection on up-facing outdoor pixels (needs reconstructed normals) | M-L | Yes |
| Underwater and wakes | Hook the underwater path at `0x4F91B0` (fog by depth, caustics on the floor, surface from below); ripple texture fed by unit positions | M | Yes |
| Ground clutter and LOD distance | Raise the CVar clamps and `GetCVarMax` as `gfxoptions.cpp` did for `farclip`; check the engine's doodad buffers hold up | S | Yes, cheapest visible gain |
| Render scale + FSR 1.0 | World colour and depth into our own sized targets from world start to `0x4F9281`, then EASU/RCAS before the UI. Every pass that assumes back-buffer size changes. | L | Yes, low priority (supersampling and weak PCs) |
| Brightness / contrast | Two sliders in the existing grading draw | S | Yes, with render scale |
| Outline mode | Redraw the target / mouseover model's draws into a mask (as `water.cpp` does for liquid), edge filter in postfx | M | Yes |
| HDR output | D3D9 cannot present HDR10 from this device; would need a D3D9Ex/11 present path and float scene targets | L | No |

## Suggested order

1. Test what is published in a real client.
2. Ground clutter and LOD distance (S).
3. Shadow range and softness (M), then volumetric fog and god rays (M).
4. Resume sky and material lighting.
5. Underwater, weather, outlines, then bounce light and render scale.

Parallel work must not share a file: GI and shadows belong to one session
(`lighting.cpp`); fog, weather and underwater to one (`atmosphere.cpp`,
`water.cpp`); detail, scale, brightness and outlines to one (`gfxoptions.cpp`,
`postfx.cpp`).

## Sources

- [Forever Visuals addon (CurseForge)](https://www.curseforge.com/wow/addons/forevervisuals)
- [LFCarry: graphics update](https://lfcarry.com/guides/wow-forever-graphics-update)
- [WoWForeverGuides: graphics settings](https://wowforeverguides.com/systems/graphics-settings)
- [vi.ki: graphics and visuals](https://wowforever.vi.ki/graphics-and-visuals)
- [games.gg: best settings](https://games.gg/world-of-warcraft/guides/wow-forever-best-graphics-settings-fps-brightness-and-ui-setup/)
