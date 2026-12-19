// gamepad.h - controller support in the client itself (XInput pads): left stick
// moves (all eight directions, backpedal included), right stick turns the camera
// through the client's own joystick-camera path, buttons run key bindings, and a
// cursor mode moves the mouse pointer for the UI. No addon.
//
// See gamepad.cpp for the reversing notes and the [GamePad] /
// [GamePadBindings] ini keys.
#pragma once

void GamePad_LoadSettings(const char* dir);
void GamePad_Install();

// The world UI's Lua is being built (nametag.cpp's hook): register the gamepad*
// CVars the Gamepad options page uses.
void GamePad_WorldLuaReady();
