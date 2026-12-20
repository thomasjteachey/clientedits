# Ground clutter and object detail in Wow.exe 3.3.5a 12340

Verified 2026-12-20 by static disassembly (peexplore.py). Used by `src/gfxoptions.cpp`.

| CVar | Callback | Engine accepts | Stock slider | Setter / value |
|---|---|---|---|---|
| groundEffectDensity (default 16) | 0x78DAB0 | 16..256 (else rejected) | 16..64 | 0x780710, int [0xCD773C] |
| groundEffectDist (default 70) | 0x78DB10 | 0..140 (else rejected; `fld [0x9E8CFC]` at 0x78DB2D) | 70..140 | 0x780730, float [0xADEEB8], square [0xCD7674] |
| environmentDetail (default 1) | 0x78DC60 | clamped 0.5..1.5 (`fld [0xA41B18]` at 0x78DC7D) | 0.5..1.5 | 0x78F570 scales the object fade distances at 0xADF350.. |

Both float constants have other readers, so only the two instructions are repointed.
`GetCVarMax` (0x514E80) answers nil for all three (only farclip and extShadowQuality),
so the stock sliders are sized by VideoOptionsPanels.lua; CenturionGraphics.lua widens them.

## Do the doodad buffers hold up?

- Placement (0x7D3490..0x7D3871): one pass per density step, arrays `[0xD30148 + i*8]`,
  room for exactly 256 before the next global (0xD30948). 256 is the hard limit; do not raise it.
- Buffer size (0x7B2A9D): `min(density*64, 0x1000)` per chunk slot, so it stops growing at 64.
- Appending (0x7B31E0): a doodad that does not fit a slot goes to another of the chunk's 4 slots;
  when none fits it is dropped (0x7B3283). No overrun.
- Buffer pool (0x7B2CA0): takes a freed pair, and creates a new one when the pool is empty, so
  a longer distance costs memory, not a crash. Chunks within 300 yd are about 4.5x those within 140.
