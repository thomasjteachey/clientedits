-- CenturionSky.lua: Video Options > Centurion Graphics > Sky, the subpage for
-- the client-tweaks DLL's sky (src/sky.cpp): a scattering sky in each zone's
-- own colours, layered clouds and the haze that fades far land into the sky.
-- Its own page because World is full. Built with CenturionGraphics_NewPage
-- (CenturionGraphics.lua, loaded before this file).
--
-- Each control is a CVar the DLL registers (gfxoptions.cpp, g_opts[]) before
-- FrameXML loads; the DLL reads them every 250 ms and saves them to
-- AnimSpeedFix.ini [Sky]. On a DLL without the sky, GetCVar raises for
-- centurionSky and no page is added. Everything follows the master switch,
-- centurionGraphics; Clouds and Distance haze also follow Realistic sky.

local function Get(cvar)
	local ok, value = pcall(GetCVar, cvar);
	if ok then
		return value;
	end
end

if ( not VideoOptionsFrame or not CenturionGraphics_NewPage or not VideoOptionsCenturionGraphicsPanel
	or Get("centurionGraphics") == nil or Get("centurionSky") == nil ) then
	return;
end

local sky = CenturionGraphics_NewPage("VideoOptionsCenturionSkyPanel", "Sky",
	VideoOptionsCenturionGraphicsPanel.name, "Sky",
	"The sky above and the air between you and the horizon. Needs Centurion graphics on.",
	{ centurionSky = "1", centurionSkyClouds = "1", centurionSkyCloudCover = "0.20",
	  centurionSkyHaze = "1", centurionSkyHazeStrength = "0.35",
	  centurionDarkNights = "1", centurionNightDarkness = "0.50" });

-- Left column: the sky and its clouds
local above = sky:Header("Sky", sky.subtitle, 0, -14);
local skyBox = sky:Check("Sky", "centurionSky", "Realistic sky",
	"A sky that glows around the sun, brightens toward the horizon and warms at sunrise and sunset, "..
	"in each zone's own colors, with the sun and moon in it.\n\n"..
	"Zones with a sky of their own (Nagrand, Icecrown and the like) keep it.\n\nOff gives the game's own sky back.",
	above, -2, -6);
local clouds = sky:Check("SkyClouds", "centurionSkyClouds", "Clouds",
	"Soft, drifting clouds lit from the sun's side, with thin high streaks above them, in place of "..
	"the game's flat cloud layer.", skyBox, 0, -2);
local cover = sky:Slider("SkyCloudCover", "centurionSkyCloudCover", "Cloud amount",
	"How much of the sky the clouds cover.", 0, 1, 0.05, clouds, 4, -18);

-- Below: darker nights (sky.cpp), on a DLL that has it. Not tied to Realistic sky.
local nightSlider;
if ( Get("centurionDarkNights") ) then
	local night = sky:Header("Night", cover, -4, -26);
	local dark = sky:Check("DarkNights", "centurionDarkNights", "Darker nights",
		"Out in the open world, night falls for real: it darkens after sunset, is darkest from 11 PM to "..
		"3 AM and lightens toward sunrise, so torches, fires and spells stand out.\n\n"..
		"Inside buildings, dungeons, raids and battlegrounds nothing changes.", night, -2, -6);
	nightSlider = sky:Slider("NightDarkness", "centurionNightDarkness", "Night darkness",
		"How dark the darkest hours get.", 0, 1, 0.05, dark, 4, -18);
end

-- Right column: the air
local air = sky:Header("Distance", above, 0, 0);
air:ClearAllPoints();
air:SetPoint("TOPLEFT", above, "TOPLEFT", 200, 0);
local haze = sky:Check("SkyHaze", "centurionSkyHaze", "Distance haze",
	"Far hills, mountains and towers fade into the color of the sky behind them, warmest toward the sun.",
	air, -2, -6);
sky:Slider("SkyHazeStrength", "centurionSkyHazeStrength", "Haze strength",
	"How much the far distance fades into the sky.", 0, 1, 0.05, haze, 4, -18);

-- Clouds and haze follow the sky box as well as the master switch.
function sky:extraRefresh()
	local on = Get("centurionGraphics") == "1" and skyBox:GetChecked();
	for _, box in ipairs({ clouds, haze }) do
		if ( on ) then
			BlizzardOptionsPanel_CheckButton_Enable(box, true);
		else
			BlizzardOptionsPanel_CheckButton_Disable(box);
		end
	end
	for _, slider in ipairs(self.sliders) do
		if ( slider ~= nightSlider and not (on and self.owners[slider]:GetChecked()) ) then
			BlizzardOptionsPanel_Slider_Disable(slider);
		end
	end
end

OptionsFrame_AddCategory(VideoOptionsFrame, sky);
CenturionGraphics_ShowInList();
