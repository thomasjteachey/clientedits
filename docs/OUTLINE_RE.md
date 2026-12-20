# Unit outline (target and mouseover): client facts

Verified 2026-12-20 by static disassembly (peexplore.py). Used by `src/outline.inl`.

| What | Address | Notes |
|---|---|---|
| scene element dispatch | 0x823A7A | `jmp [type*4 + 0x823C90]` on the element's type ([state+0x50]->+0) |
| one scene batch ("Batch: model=%s index=%d") | call at 0x823A83 -> 0x8203B0 | type 0; thiscall, ecx = the scene's draw state, plain ret; the only caller. Hooked |
| draw state's model | state+0x60 | the CM2Model (+0x2C its renderData, +0x98 its bone palette) |
| other types | 0x820720 BatchProj, 0x820AE0 BatchDoodad, 0x820F40 ribbons, 0x8214E0 particles, 0x8230D0 | not hooked |
| shadow casters only | 0x829F13 -> 0x829BA0 (in 0x829E40 <- 0x82DA40 <- 0x7BC3BA, the sun-shadow render) | the first outline hooked this: it never saw the scene, only the shadow pass (whose mask draw caused the black screen) |
| model's parent | CM2Model+0x48 | set by the attach function 0x831630; gear, weapons, rider -> mount |
| unit's model | unit+0xB4 | |
| target guid | 0x00BD07B0 | (lo, hi) |
| mouseover guid | 0x00BD07A0 | (lo, hi); written at 0x51F82D |
| ObjectPtr | 0x4D4DB0 | cdecl(lo, hi, typeMask 8 = unit, file, line) |

The mask draw swaps vtable slot 82 (DrawIndexedPrimitive) only for the length of one batch
call, so it never chains permanently on top of lighting.cpp's hook.

Known limit: the mask is depth-tested when the unit is drawn, so something drawn later in
front of it (another model) can leave a bit of line over itself.
