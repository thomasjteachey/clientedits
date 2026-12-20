// postfx.h - the post-world image pass: edge anti-aliasing and sharpening,
// drawn after the world and the client's own full-screen glow, before the UI
// (so text and icons stay crisp). The WoW Forever "anti-aliasing + image
// sharpening" options, rebuilt for 3.3.5a. See postfx.cpp.
#pragma once

// Read [PostFX] from AnimSpeedFix.ini (dir = folder of this DLL, with the
// trailing backslash). Safe with no ini present.
void PostFx_LoadSettings(const char* dir);

// Verify the end-of-world call site and re-point it. Fails safe on any
// mismatch: logs and leaves the renderer alone.
void PostFx_Install();
