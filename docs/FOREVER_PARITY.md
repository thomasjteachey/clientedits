# WoW Forever rendering parity: where the 3.3.5 client stands

Audited 2026-12-20 against clientedits `44204a6` (client-tweaks 1.00094, patch-enUS-A 1.00414).

## Read this first

- **"Live" means published, not proven.** Almost none of it has been checked in a
  real client. A client test pass is worth more than any new feature below.
- **The sky is not in the build yet.** Its session was interrupted before
  committing. Per-pixel material lighting phase 1 is LIVE (client-tweaks 1.00105,
  A 1.00424); phase 2 (texture normal maps + G-buffer) is LIVE in client-tweaks
  1.00109, A 1.00426; phase 3 (terrain layers, point lights, normal-map pack)
  is LIVE in 1.00111 (MATERIAL_LIGHTING_RE.md).
- **The Forever feature list comes from fan guides and an addon page**, not Blizzard
  (no Forever client is installed here). The guides disagree on names and levels.

## Status by feature

LIVE = in the published DLL. STOCK = the 3.3.5 client already does it.
STALLED = a session exists, nothing committed. MISSING = not started.

| Area | WoW Forever | Ours | Status |
|---|---|---|---|
| Modern / Classic switch | Experience preset | `centurionGraphics` master switch | LIVE |
| Global illumination ("Secondary Lighting") | Fair to Ultra, custom ray/probe tracer | Screen-space bounce light (`centurionGI`): only what is on screen bounces | LIVE, simpler than theirs |
| Sun shadows | 4 cascades or virtual shadow maps, an interior cascade, cloud shadows ([shader study](FOREVER_SUN_SHADOWS.md)) | Low/High/Ultra: 2 cascades to 150-180 yd plus a far terrain map to 500 / 900 yd (Ultra: also buildings and models in view), off indoors | LIVE |
| Soft shadows, quality levels | Fixed Poisson PCF, 1/5/32 taps; no PCSS | PCSS-style penumbra at High/Ultra, `centurionShadowQuality` | LIVE |
| Contact shadows | (not named) | Screen-space march | LIVE |
| Ambient occlusion | SSAO levels | Half-res hemisphere SSAO, on/off | LIVE |
| Ray-traced shadows | Removed from Forever (1 Oct) | none | no gap |
| Point lights | Part of the lighting model | Per pixel, from the game's M2/WMO lights, max 32, no shadows | LIVE |
| Material shading, normal maps | PBR named only for water | Screen-space surface detail (bumps from height-from-luma) + Blinn-Phong/Fresnel sheen; texture normal maps (`_n.blp` or generated) through a G-buffer on models, buildings and every terrain layer, also read by point lights and bounce light; optional prebuilt pack (docs/MATERIAL_LIGHTING_RE.md) | LIVE (phase 3) |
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
| Weather | More and better rain, density | Our own rain streaks and snow flakes round the camera, wet ground with puddles, reflections and drop rings (`centurionWeather`, `centurionWetSurfaces`; docs/WEATHER_RE.md). No per-pixel roof test | LIVE |
| Bloom | On, with user multiplier | Dual-filter bloom + strength | LIVE |
| Tone mapping, grading, exposure | Part of the look | Filmic curve, zone split toning, auto exposure | LIVE |
| Sharpening | Image-based sharpening | Clamped unsharp mask + strength | LIVE |
| Brightness / contrast | Sliders | Two sliders in the grading draw (client-tweaks 1.00096) | LIVE |
| Anti-aliasing | FXAA / CMAA2 family, MSAA | Our edge AA (MSAA must be off with our effects) | LIVE |
| Texture filtering | Up to 16x anisotropic | `textureFilteringMode` | STOCK |
| View distance | Long | 2500 yd (stock 1583) | LIVE |
| Ground clutter, object/LOD detail | Much higher density and range | Density 256, grass 300 yd, detail 300 % (1.00095, `docs/GROUND_DETAIL_RE.md`) | LIVE |
| Outline mode | Outlines units/objects | Target and mouseover, visible parts only (1.00100, `docs/OUTLINE_RE.md`); objects not | LIVE |
| Render scale, resampling | Percentage, FSR 1.0 (no DLSS) | Percentage 50-100 with FSR 1.0 (`docs/RENDER_SCALE.md`); no supersampling; untested in a client | DONE |
| HDR output | Native, off by default, console only | 8-bit D3D9 output; possible for players on DXVK (see [HDR on DXVK](#hdr-on-dxvk)) | MISSING |
| Depth of field, motion blur | Not found in any source | none | no gap |
| HD character models, textures | HD/SD switch | asset conversion, out of scope | excluded |

## The gaps, how to close them, and size

| Gap | Approach in this DLL | Size | Build it? |
|---|---|---|---|
| Bounce light beyond the screen | Probe GI needs world data we do not have. | L | No (screen-space bounce shipped) |
| Shadow check in a real client | Range, softness and cost are only tested offline. | S | Yes |
| Sun shadow parity (shader study, docs/FOREVER_SUN_SHADOWS.md) | Shade takes the ambient hue (per-channel), texture bumps in the sun N.L, cloud shadows, normal offset by angle; later indoors + more cascades | S-M each | Yes, shade colour first |
| Volumetric fog + god rays | Half-res ray march through the existing sun shadow atlas in `atmosphere.cpp`, plus point lights as fog glow; god rays fall out of it | M | Yes |
| Weather | Done (docs/WEATHER_RE.md); left: per-pixel roof test, sandstorm, weather-reactive fog | M-L | Yes |
| Underwater and wakes | Hook the underwater path at `0x4F91B0` (fog by depth, caustics on the floor, surface from below); ripple texture fed by unit positions | M | Yes |
| Ground clutter and LOD distance | Raise the CVar clamps and `GetCVarMax` as `gfxoptions.cpp` did for `farclip`; check the engine's doodad buffers hold up | S | Yes, cheapest visible gain |
| Render scale + FSR 1.0 | Built (`src/renderscale.cpp`, `docs/RENDER_SCALE.md`). Supersampling above 100 % is left | S | Supersampling only if wanted |
| Brightness / contrast | Two sliders in the existing grading draw | S | Yes, with render scale |
| Outline mode | Redraw the target / mouseover model's draws into a mask (as `water.cpp` does for liquid), edge filter in postfx | M | Yes |
| HDR output | Plain D3D9 cannot present HDR10. Under DXVK it can: [HDR on DXVK](#hdr-on-dxvk) | L | After a client test pass; DXVK players only |

## HDR on DXVK

Checked 2026-12-20 against DXVK master (`src/d3d9/d3d9_interfaces.h`); latest
release 3.2.1 (8 Dec), so 3.1.1 should have it too.
D3D9 has no HDR API, but DXVK's d3d9 adds `ID3D9VkExtSwapchain`
(uuid `13776e93-4aa9-430a-a4ec-fe9e281181d5`), reachable by QueryInterface on the
swapchain:

```
BOOL    CheckColorSpaceSupport(VkColorSpaceKHR ColorSpace);
HRESULT SetColorSpace(VkColorSpaceKHR ColorSpace);
HRESULT SetHDRMetaData(const VkHdrMetadataEXT* pHDRMetadata);
HRESULT GetCurrentOutputDesc(D3D9VkExtOutputMetadata* pOutputDesc); // primaries, min/max nits
void    UnlockAdditionalFormats();
```

The header does not say which formats `UnlockAdditionalFormats` unlocks
(presumably 10-bit and FP16 back buffers). Check that before relying on it.

**Plan (size L):**

1. At device creation, QueryInterface the swapchain for `ID3D9VkExtSwapchain`;
   none = native D3D9, stay SDR. Otherwise `UnlockAdditionalFormats`, a 10-bit
   (or FP16) back buffer, `CheckColorSpaceSupport` +
   `SetColorSpace(VK_COLOR_SPACE_HDR10_ST2084_EXT)`, metadata from
   `GetCurrentOutputDesc`.
2. Render the world into an FP16 target instead of the 8-bit back buffer (as
   `lighting.cpp` already swaps the depth buffer); otherwise everything above 1
   is clipped before we see it.
3. The post chain (`postfx.cpp`: bloom, exposure, tone curve) maps to the
   display's real peak in PQ instead of into 0..1.
4. Draw the UI after it at a paper-white level (a slider, ~200 nits).

**What it buys:** the 3.3.5 shaders saturate their lighting, so ordinary
surfaces stay as they are. The gain is the sky and sun, bloom, additive spell
and fire effects, and water glints, where Forever's HDR shows.

**Limits:** DXVK players only (the launcher would ship DXVK's d3d9.dll as an
option), Windows HDR must be on, and DXVK may also need `DXVK_HDR=1`
(unconfirmed for d3d9). Native D3D9 players keep the SDR path.

## Suggested order

1. Test what is published in a real client.
2. Ground clutter and LOD distance (S).
3. Shadow range and softness (M), then volumetric fog and god rays (M).
4. Resume the sky; material lighting phase 3 is LIVE (terrain maps, pack; the launcher release for the pack left).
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
