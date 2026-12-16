// portrait.h - WC3-style unit portraits: a model's own portrait model.
//
// Warcraft III draws a unit's portrait with a separate model (<unit>_portrait.mdx)
// seen through that model's own camera. The 3.3.5 client draws every unit-frame
// portrait with a clone of the unit's world model and its camera 0. With this
// module, when <model>_portrait.m2 exists next to a unit's model in the client's
// archives, the portrait is drawn with that model instead (its camera 0, its
// Stand). Every other model is untouched. See portrait.cpp for the addresses.
#pragma once

// Read [Portrait] from AnimSpeedFix.ini (dir = folder of this DLL, with the
// trailing backslash). No ini = defaults: ON.
void Portrait_LoadSettings(const char* dir);

// Verify the client bytes, then retarget the portrait renderer's model clone.
// Fails safe (logs and leaves the client untouched) on any signature mismatch.
void Portrait_Install();
