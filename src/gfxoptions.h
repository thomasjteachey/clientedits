// gfxoptions.h - the Video > Effects > Centurion Graphics page's CVars
// (framexml/CenturionGraphics.lua), bridged to AnimSpeedFix.ini.
#pragma once

// Read the ini values the CVars start from (call before WorldLuaReady).
void GfxOptions_LoadSettings(const char* dir);

// Register the CVars (nametag.cpp's world-Lua hook, before FrameXML loads).
void GfxOptions_WorldLuaReady();

// Every 250 ms at most: a CVar the page changed is written to its ini key,
// where lighting.cpp / postfx.cpp re-read it (they watch the ini's time).
void GfxOptions_Poll();
