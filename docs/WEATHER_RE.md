# Weather in 3.3.5a (12340), and what atmosphere.cpp adds

## The client's weather (verified with reversing/peexplore.py)

| Address | What it is |
|---|---|
| `0x00526A70` | SMSG_WEATHER handler (logs "Weather changed to %d, intensity %f"), calls `0x7846A0` with `ecx = [0xCD7544]` |
| `0x007846A0` | set weather (thiscall): type 0..3, target intensity (clamped 0..1), Weather.dbc row, abrupt flag |
| `0x00784870` | per-frame update: eases the current intensity toward the target |
| `0x00CD7544` | pointer to the weather object |
| object `+0x00 / +0x04 / +0x08` | target / previous / **current** intensity |
| object `+0x20` | type (Weather.dbc EffectType: 1 rain, 2 snow, 3 sandstorm) |
| `0x0077F030` | weather render: `mov ecx,[0xCD7544]; jmp 0x78CA50` (three particle lists: `0x78AE20`, `0x78BA60`, `0x78C3E0`; textures `textures\Weather\*.blp`; CVar `weatherDensity`) |
| `0x004F9175` | the call to it in the world orchestrator, after the liquid pass (under water: `0x4F91AB`, left alone) |

## What the DLL does (src/atmosphere.cpp, `[Weather]`)

- **Heavier rain and snow** (`centurionWeather`, amount `centurionWeatherDensity` 0..2): `0x4F9175`
  is re-pointed; after the client's own weather, our streaks / flakes are drawn as a static box of
  quads repeating round the camera in world space, faded against the depth copy. Up to 12000.
  Sandstorms are left to the client.
- **Wet ground** (`centurionWetSurfaces`): a wetness that builds over 20-60 s of rain and dries over
  70 s (a teleport starts dry). Drawn at the frame hook before the fog: up-facing surfaces (normal
  from depth) darken, gather puddles (world-space noise), reflect (16-step screen march, fog-tinted
  sky fallback) and show drop rings within 40 yd. Nothing past 150 yd.

## Limits

- No per-pixel roof test: both fade out by the **player's** indoors flag, so from a doorway the
  inside can look wet, and under a small overhang rain still falls.
- "Up-facing" includes creatures' and players' shoulders and heads (they get wet too, no puddles).
- Rain streaks are clipped by the opaque depth only, so they show "through" a water surface.

## To check in a real client

- `AnimSpeedFix` log: no "weather pass is not hooked"; on rain, the line "weather: type 1 ...".
- Rain (Stranglethorn, Duskwood) and snow (Winterspring, Dun Morogh): amount, streak size at
  1080p+, that the object's `+0x08` / `+0x20` really drive it (start and stop).
- Wet ground: darkness, puddle size, reflection noise, ring speed; drying after the rain stops.
- Indoors and under water: nothing of ours.
- `.wchange 1 1.0` / `.wchange 2 1.0` (GM) forces weather for testing.
- Frame time in heavy rain.
