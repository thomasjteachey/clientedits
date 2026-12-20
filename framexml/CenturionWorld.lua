-- CenturionWorld.lua: Video Options > Centurion Graphics > World, the subpage of
-- Centurion graphics for what the client-tweaks DLL adds to the world itself:
-- water (src/water.cpp), height fog, ground mist, sun shafts, soft particles
-- and weather (src/atmosphere.cpp). Point lights moved to the Lighting page on 2026-12-20. The first page
-- (CenturionGraphics.lua) keeps the master switch and the Lighting and Image pages.
--
-- Each control is a CVar the DLL registers (gfxoptions.cpp, g_opts[]) before
-- FrameXML loads. The DLL reads them every 250 ms and saves them to
-- AnimSpeedFix.ini, so every change acts at once: no Okay/Apply, no restart.
-- On a client without the DLL, GetCVar raises for the unknown names, and the
-- page is not added at all. Everything here follows the master switch,
-- centurionGraphics, on the first page.
--
-- To add a section: a header under the last control of a column, its
-- Check()/Slider() calls, its DEFAULTS, and (for a slider) its owner box in
-- Refresh's owners. The panel area is 413 x 428: two columns 200 apart.

local MASTER = "centurionGraphics";

local function Get(cvar)
	local ok, value = pcall(GetCVar, cvar);
	if ok then
		return value;
	end
end

-- Each section shows only when the DLL has its CVars, so a DLL that has one
-- feature and not yet another still gets a page with what it has.
local HAS_WATER = Get("centurionWater") ~= nil;
local HAS_UNDERWATER = HAS_WATER and Get("centurionUnderwater") ~= nil;
local HAS_WEATHER = Get("centurionWeather") ~= nil;
local HAS_AIR = Get("centurionHeightFog") ~= nil;
local HAS_VOLUMETRICS = HAS_AIR and Get("centurionVolumetrics") ~= nil;
local HAS_MIST = HAS_AIR and Get("centurionGroundMist") ~= nil;

if ( not VideoOptionsFrame or not VideoOptionsCenturionGraphicsPanel or Get(MASTER) == nil
	or not (HAS_WATER or HAS_AIR or HAS_WEATHER) ) then
	return;
end

local panel = CreateFrame("Frame", "VideoOptionsCenturionWorldPanel", VideoOptionsFramePanelContainer);
panel.name = "World";
panel.parent = VideoOptionsCenturionGraphicsPanel.name;
panel:Hide();

local title = panel:CreateFontString(nil, "ARTWORK", "GameFontNormalLarge");
title:SetPoint("TOPLEFT", 16, -16);
title:SetText("World");

local subtitle = panel:CreateFontString(nil, "ARTWORK", "GameFontHighlightSmall");
subtitle:SetPoint("TOPLEFT", title, "BOTTOMLEFT", 0, -8);
subtitle:SetPoint("RIGHT", panel, "RIGHT", -24, 0);
subtitle:SetJustifyH("LEFT");
subtitle:SetJustifyV("TOP");
subtitle:SetHeight(24);
subtitle:SetText("The world around you: air, water and weather. Needs Centurion graphics on (the page above).");

local checks, sliders = {}, {};

local function Check(name, cvar, label, tip, anchor, x, y)
	local check = CreateFrame("CheckButton", "VideoOptionsCenturionWorld"..name, panel,
		"OptionsCheckButtonTemplate");
	check:SetPoint("TOPLEFT", anchor, "BOTTOMLEFT", x, y);
	_G[check:GetName().."Text"]:SetText(label);
	check.tooltipText = tip;
	check.cvar = cvar;
	check:SetScript("OnClick", function(self)
		local on = self:GetChecked() and true or false;
		PlaySound(on and "igMainMenuOptionCheckBoxOn" or "igMainMenuOptionCheckBoxOff");
		SetCVar(cvar, on and "1" or "0");
		panel.refresh(panel);
	end);
	tinsert(checks, check);
	return check;
end

local function Slider(name, cvar, label, tip, lo, hi, step, anchor, x, y)
	local slider = CreateFrame("Slider", "VideoOptionsCenturionWorld"..name, panel, "OptionsSliderTemplate");
	slider:SetWidth(160);
	slider:SetPoint("TOPLEFT", anchor, "BOTTOMLEFT", x, y);
	slider:SetMinMaxValues(lo, hi);
	slider:SetValueStep(step);
	slider.tooltipText = tip;
	slider.cvar = cvar;
	_G[slider:GetName().."Low"]:SetText("Low");
	_G[slider:GetName().."High"]:SetText("High");
	_G[slider:GetName().."Text"]:SetText(label);
	slider:SetScript("OnValueChanged", function(self, value)
		value = math.floor(value / step + 0.5) * step;
		if ( not self.loading ) then
			SetCVar(cvar, format("%.2f", value));
		end
	end);
	tinsert(sliders, slider);
	return slider;
end

-- Everything follows the master switch; a slider follows its box too.
local owners = {};

-- The top of both columns: an empty, hidden anchor (it held the point lights
-- until they moved to the Lighting page).
local lights = panel:CreateFontString(nil, "ARTWORK", "GameFontNormal");
lights:SetPoint("TOPLEFT", subtitle, "BOTTOMLEFT", 0, -14);
lights:Hide();
local leftLast = nil;           -- the left column's last control, for the next section

-- Left column: fog and particles (src/atmosphere.cpp)
if ( HAS_AIR ) then
	local air = panel:CreateFontString(nil, "ARTWORK", "GameFontNormal");
	if ( leftLast ) then
		air:SetPoint("TOPLEFT", leftLast, "BOTTOMLEFT", -2, -26);
	else
		air:SetPoint("TOPLEFT", lights, "TOPLEFT", 0, 0);
	end
	air:SetText("Air");

	local fog = Check("HeightFog", "centurionHeightFog", "Height fog",
		"Mist gathers low down, in valleys and on the ground below you, and thins out higher up, "..
		"in the color of the zone's own fog.", air, -2, -6);
	local above = fog;
	if ( HAS_MIST ) then
		local mist = Check("GroundMist", "centurionGroundMist", "Ground mist",
			"A thin layer of mist drifts along the ground around you, out in the open. It thins out a few "..
			"yards up and further away, and is gone indoors, under water, while swimming and while flying.",
			fog, 0, -2);
		local mistStrength = Slider("GroundMistStrength", "centurionGroundMistStrength", "Mist thickness",
			"How thick the ground mist is.", 0, 2, 0.05, mist, 4, -18);
		owners[mistStrength] = mist;
		above = mistStrength;
	end
	local soft = Check("SoftParticles", "centurionSoftParticles", "Soft particles",
		"Spell effects, fire and smoke fade out where they meet the ground and walls instead of "..
		"ending in a hard line.", above, above == fog and 0 or -4, above == fog and -2 or -18);
	if ( HAS_VOLUMETRICS ) then
		local shafts = Check("Volumetrics", "centurionVolumetrics", "Sun shafts and glow",
			"Beams of sunlight through trees and past towers and ridges, and torches and spells glowing "..
			"in the air around them.\n\nThe beams need Sun shadows, the glow needs Point lights (both on the Lighting page).", soft, 0, -2);
		local strength = Slider("VolumetricStrength", "centurionVolumetricStrength", "Shaft strength",
			"How bright the beams of sunlight and the glow around lights are.", 0, 2, 0.05, shafts, 4, -18);
		owners[strength] = shafts;
	end
end

-- Right column: water (src/water.cpp)
if ( HAS_WATER ) then
	local water = panel:CreateFontString(nil, "ARTWORK", "GameFontNormal");
	water:SetPoint("TOPLEFT", lights, "TOPLEFT", 200, 0);
	water:SetText("Water");

	local waterBox = Check("Water", "centurionWater", "Realistic water",
		"Lakes, rivers and the sea show what lies under them, clear in the shallows and deep in their own "..
		"colour, with calm waves and the sun glinting on them, as in WoW Forever. Magma and slime keep their "..
		"look, with soft edges.\n\nOff gives the game's own water back.", water, -2, -6);
	local reflections = Check("WaterReflections", "centurionWaterReflections", "Reflections",
		"The water mirrors the sky, the shore and everything standing by it.", waterBox, 0, -2);
	-- No wave strength setting: each liquid's waves are its own, as in WoW Forever.
	-- Reflections follow the water box like a slider does.
	reflections.owner = waterBox;
	if ( HAS_UNDERWATER ) then
		local wakes = Check("Wakes", "centurionWakes", "Ripples and wakes",
			"Swimmers and waders leave rings and wakes on the water.", reflections, 0, -2);
		wakes.owner = waterBox;
		Check("Underwater", "centurionUnderwater", "Underwater view",
			"Under water: the surface seen from below, light playing on the floor and a haze that thickens "..
			"with distance.", wakes, 0, -2);
	end
end

-- Right column, below the water: weather (src/atmosphere.cpp)
if ( HAS_WEATHER ) then
	local weather = panel:CreateFontString(nil, "ARTWORK", "GameFontNormal");
	local below = _G["VideoOptionsCenturionWorldUnderwater"] or _G["VideoOptionsCenturionWorldWaterReflections"];
	if ( below ) then
		weather:SetPoint("TOP", below, "BOTTOM", 0, -14);
		weather:SetPoint("LEFT", lights, "LEFT", 200, 0);
	else
		weather:SetPoint("TOPLEFT", lights, "TOPLEFT", 200, 0);
	end
	weather:SetText("Weather");

	local precip = Check("Weather", "centurionWeather", "Heavier rain and snow",
		"More rain and snow, drawn as streaks and flakes all around you, on top of the game's own.",
		weather, -2, -6);
	local density = Slider("WeatherDensity", "centurionWeatherDensity", "Rain and snow amount",
		"How thickly our rain and snow fall.", 0, 2, 0.05, precip, 4, -18);
	owners[density] = precip;
	Check("WetSurfaces", "centurionWetSurfaces", "Wet ground",
		"Rain darkens the ground, gathers in puddles that mirror the world, and splashes where it lands.",
		density, -4, -18);
end

local function Refresh(self)
	local on = Get(MASTER) == "1";
	for _, check in ipairs(checks) do
		check:SetChecked(Get(check.cvar) == "1");
		if ( on and (not check.owner or check.owner:GetChecked()) ) then
			BlizzardOptionsPanel_CheckButton_Enable(check, true);
		else
			BlizzardOptionsPanel_CheckButton_Disable(check);
		end
	end
	for _, slider in ipairs(sliders) do
		slider.loading = true;
		slider:SetValue(tonumber(Get(slider.cvar)) or 0);
		slider.loading = nil;
		if ( on and owners[slider]:GetChecked() ) then
			BlizzardOptionsPanel_Slider_Enable(slider);
		else
			BlizzardOptionsPanel_Slider_Disable(slider);
		end
	end
end

local DEFAULTS = {};
if ( HAS_WATER ) then
	DEFAULTS.centurionWater = "1";
	DEFAULTS.centurionWaterReflections = "1";
end
if ( HAS_UNDERWATER ) then
	DEFAULTS.centurionWakes = "1";
	DEFAULTS.centurionUnderwater = "1";
end
if ( HAS_AIR ) then
	DEFAULTS.centurionHeightFog = "1";
	DEFAULTS.centurionSoftParticles = "1";
end
if ( HAS_MIST ) then
	DEFAULTS.centurionGroundMist = "1";
	DEFAULTS.centurionGroundMistStrength = "1.00";
end
if ( HAS_VOLUMETRICS ) then
	DEFAULTS.centurionVolumetrics = "1";
	DEFAULTS.centurionVolumetricStrength = "1.00";
end

if ( HAS_WEATHER ) then
	DEFAULTS.centurionWeather = "1";
	DEFAULTS.centurionWeatherDensity = "2.00";
	DEFAULTS.centurionWetSurfaces = "1";
end

-- Changes apply at once, so Okay and Cancel have nothing to do; Defaults puts
-- this page back to how it ships.
panel.okay = function() end;
panel.cancel = function() end;
panel.refresh = Refresh;
panel.default = function(self)
	for cvar, value in pairs(DEFAULTS) do
		pcall(SetCVar, cvar, value);
	end
	Refresh(self);
end;
panel:SetScript("OnShow", Refresh);

OptionsFrame_AddCategory(VideoOptionsFrame, panel);

-- Listed under Centurion Graphics without the player having to open its [+].
CenturionGraphics_ShowInList();
