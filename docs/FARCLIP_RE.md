# farclip (view distance) in Wow.exe 3.3.5a 12340

Verified 2026-12-19 by static disassembly (peexplore.py). Used by `src/gfxoptions.cpp`.

| What | Address | Notes |
|---|---|---|
| CVar registration | 0x78E4FC..0x78E517 | name "farclip" 0x9F57A0, help 0xA3F6E0, callback 0x78D780, CVar* stored at [0xCD8580] |
| CVar callback | 0x78D780 | parses the value (0x76FB80), calls the setter 0x780800, always accepts |
| Setter | 0x780800 | clamps via 0x780770, stores target [0xCD7748] (eased copy [0xCD7744]), then 0x7B7320 |
| World-entry re-read | 0x781430 | reads [0xCD8580]+0x2C (float value), clamps again |
| Clamp | 0x780770 | min float [0xA3E708] = 183.33; max float [0xA3E710] = 1583.33, or [0xA3E70C] = 791.67 when the GPU check (arg2 >= 0x212 and not 0x21F/0x23F, then 0x86B4C0 video memory <= 1 GB) fails, unless farClipOverride ([0xCD85C8], callback 0x78DC30) >= 1 |
| GetCVarMax("farclip") | 0x514EFE (game), 0x4DE05A (glue) | answers the double [0x9F57D8] = 1277.0; the stock options code sizes the View Distance slider from it (OptionsPanelTemplates.lua BlizzardOptionsPanel_GetCVarMaxSafe) |
| Tile streaming box | 0x7CC0B0 | radius = [0xADEECC] * farclip * [0xA3FABC], in 64x64 tile grid, +-2 margin, clamped 0..63 |

The three caps (0xA3E70C, 0xA3E710, 0x9F57D8) have no other readers. The DLL sets all
three to `[View] MaxDistance` (default 2500) at load after checking the stock values.
