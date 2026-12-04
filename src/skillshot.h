// skillshot.h - League-style skillshot arrow in place of the round ground
// reticle, for the spells listed in [SkillShot] (Frost mage Snowball, 81600).
//
// See skillshot.cpp for the Wow.exe addresses and skillshot_math.h for the
// geometry.
#pragma once

// Read [SkillShot] from AnimSpeedFix.ini (dir = folder of this DLL, with the
// trailing backslash). Safe with no ini present - compiled-in defaults.
void SkillShot_LoadSettings(const char* dir);

// Verify the three call sites, then re-point them. Fails safe (logs and
// leaves the stock reticle alone) on any mismatch or missing texture.
void SkillShot_Install();
