// exefixes.h - small Wow.exe fixes, ported from St0ny's AIO WoW EXE Patcher
// (MIT, github.com/Raz0r1337/St0nys-AIO-WoW-EXE-Patcher) to run from this DLL
// instead of rewriting Wow.exe. See exefixes.cpp for the addresses.
//
//   [ExeFixes] LightsStay   lights stay on while their model is off-screen
//   [ExeFixes] SolidZoom    your character never fades when the camera is close
//   [ExeFixes] IconSnap     icons in text (|T..|t) land on whole pixels
//   [ExeFixes] HDPortraits  unit-frame portraits render at 256 px (stock 64);
//                           read at start-up only (needs a client restart)
//   [ExeFixes] HDFonts      HD text through Lexara\lexara.dll; live (CVar callback)
//   [ExeFixes] LoadLexara   0: never load Lexara (if it ever crashes a client)
#pragma once

// Read [ExeFixes] from AnimSpeedFix.ini (dir = folder of this DLL, with the
// trailing backslash). Safe with no ini present.
void ExeFixes_LoadSettings(const char* dir);

// Verify the client bytes and apply what is on. Fails safe per fix.
void ExeFixes_Install();

// Re-read the ini (at most once a second) and switch the live fixes
// (everything but HDPortraits). Called from GfxOptions_Poll.
void ExeFixes_Poll();

// The centurionHDFonts CVar callback to register (a jmp inside Wow.exe's .text),
// or NULL when HD fonts cannot be switched live. Valid after ExeFixes_Install.
void* ExeFixes_HDFontsCallback();
