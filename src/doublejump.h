// doublejump.h - Survival hunter alternate capstone: one extra jump in the air.
//
// Client side of the mechanic (server side: worldserver MovementHandler +
// src/server/game/Movement/DoubleJump.*). See doublejump.cpp for the Wow.exe
// addresses and docs/DOUBLE_JUMP_RE.md for the investigation.
#pragma once

void DoubleJump_LoadSettings(const char* dir);
void DoubleJump_Install();

// Called by PlayerCollide's movement-clip detour (0x762E00) for every movement
// step, before the client's own world clip. `movement` is the CMovement being
// stepped. May shorten the horizontal step; returns true when it did.
bool DoubleJump_ClipStep(void* movement, float* dx, float* dy);

// Asked by JumpFlip when a JumpStart animation starts: true (once) when this
// unit air-jumped in the last moment. The air jump always flips, Acrobatics or not.
bool DoubleJump_TakeFlip(void* unit);
