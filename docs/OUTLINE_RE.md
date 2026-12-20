# Unit outline (target and mouseover): client facts

Verified 2026-12-20 by static disassembly (peexplore.py). Used by `src/outline.inl`.

| What | Address | Notes |
|---|---|---|
| M2 batch list draw | 0x829E40 | walks {model, batch, count} entries; callers 0x82DA8A, 0x82DAAD |
| one batch | call at 0x829F13 -> 0x829BA0 | thiscall, ecx = CM2Model, 6 args (ret 0x18); the only caller |
| model's parent | CM2Model+0x48 | set by the attach function 0x831630; gear, weapons, rider -> mount |
| unit's model | unit+0xB4 | |
| target guid | 0x00BD07B0 | (lo, hi) |
| mouseover guid | 0x00BD07A0 | (lo, hi); written at 0x51F82D |
| ObjectPtr | 0x4D4DB0 | cdecl(lo, hi, typeMask 8 = unit, file, line) |

The mask draw swaps vtable slot 82 (DrawIndexedPrimitive) only for the length of one batch
call, so it never chains permanently on top of lighting.cpp's hook.

Known limit: the mask is depth-tested when the unit is drawn, so something drawn later in
front of it (another model) can leave a bit of line over itself.
