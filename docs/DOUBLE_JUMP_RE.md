# Double jump (Wyvern's Leap) — Wow.exe 3.3.5a 12340 notes

Verified by disassembly 2026-12-04. Module: `src/doublejump.cpp`; server side:
`tc-lplus/src/server/game/Movement/DoubleJump.*`; design + data tool:
`tc-lplus/contrib/doublejump/README.md`.

## Jump input chain

| address | what |
|---|---|
| `0x5FBF80` | Lua `JumpOrAscendStart` (table entry `0xAD1938`). Swimming/flying (`flags & 0x2200000`) → ascend; otherwise `0x72EB80`. |
| `0x72EB80` | CGPlayer jump: vehicle-seat checks, then `0x6ECC20(time)` |
| `0x6ECC20` | queues movement event **type 0xA** (jump) into the CMovement event list (+0x138) |
| `0x6EFCCB` | local player's pump, case 0xA: `push 1; mov ecx,esi; call 0x9883F0`; on success sends **MSG_MOVE_JUMP (0xBB)** (`push 0xbb` at `0x6EFCF5`). **Hooked: call at `0x6EFCCF`.** |
| `0x6F0DD8` | remote unit MSG_MOVE_JUMP: `0x6ED990` applies the packet (copies flags incl. FALLING, position, fall time — not the launch speed, not the horizontal vector), then `call 0x9883F0` at **`0x6F0DF5` (hooked)**, which is refused because the packet already set FALLING. |
| `0x9883F0` | `CMovement::Jump(int)` thiscall, ret 4. Refuses on `flags & 0x2001800` (FLYING / FALLING / ROOT) and two flags2 checks; else `StartFalling(jump speed)`: `[0xAA33DC]` land, `[0xAA33E0]` swim. |
| `0x988370` | `StartFalling(float vz)`: refuses on `flags & 0xA00`; `0x9881D0(0)` stores start pos `+0x4C..+0x54`, facing/pitch `+0x58/+0x5C`, then `0x987EF0(0)` which **recomputes the horizontal launch from the movement keys only if FALLING is not set**; sets FALLING, fall time `+0x80 = 0`, start z `+0x84`, launch vz `+0xB8` (negative = up). |
| `0x9880C0` | stores `GetCurrentSpeed (0x987570)` into `+0x8C` (horizontal speed, frozen while falling) |
| `0x6E9FF0` | knockback apply (event 0x22): direction `+0x70/+0x74`, hspeed, vspeed → `StartFalling`; ack opcode `0xF0` |
| `0x77F310` | `CWorld::Intersect` thunk (real `0x7A3B70`), cdecl `(start, end, hit vec3, frac*, flags, 0)`; ground mask `0x100111` (as `0x714B60`) |
| `0xADFBC4` | current map id (compared with `0x212` = 530 elsewhere) |

## The trick

Clearing FALLING for one more stock `Jump(1)` makes the game perform an ordinary
jump from the current point in the air: new horizontal direction from the keys held
now at the current move speed (`0x987EF0` path), normal height, JumpStart
animation, and the pump sends MSG_MOVE_JUMP itself. No new physics. Observers run the
same retry in `RemoteJump` for players carrying marker aura 81541, so they recompute
the launch from the packet's keys/facing/position — the same inputs the jumper used.
When `0x6ED990` queues a future-dated packet, the immediate hook is skipped. After
the queue applies a jump event (type `0xA`) at `0x6ED718`, the observer runs the same
replay against the newly applied position and flags.

## Terrain guard

PlayerCollide's movement-clip detour (`0x762E00`) calls `DoubleJump_ClipStep` for
every step; after an air jump and until landing it casts the ground ray under the
target column and refuses the horizontal step when that ground is not legit
(`djsurface.h`) while the current column is. Steps are refused, never reversed, and
the `+0x4C` prediction base is corrected by PlayerCollide's existing shortfall logic.
