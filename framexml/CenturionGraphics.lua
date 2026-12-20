-- CenturionGraphics.lua: Video > Effects > Centurion Graphics, the page for
-- every Centurion graphics change made by the client-tweaks DLL: the master
-- switch, the lighting (src/lighting.cpp) and the image pass (src/postfx.cpp).
--
-- Each control is a CVar the DLL registers (centurionGraphics in lighting.cpp,
-- the rest in gfxoptions.cpp) before FrameXML loads. The DLL reads them every
-- 250 ms and saves them to AnimSpeedFix.ini, so every change acts at once: no
-- Okay/Apply, no restart. On a client without the DLL, GetCVar raises for the
-- unknown names, and the page is not added at all.
--
-- Bloom replaces the game's own Full-Screen Glow: while Centurion graphics and
-- Bloom are both on, ffxGlow is off; switching either off turns the glow back
-- on, so the two never stack and turning ours off never leaves the game bare.
--
-- The panel area is 413 x 428 (OptionsFrameTemplate): two columns.

local MASTER = "centurionGraphics";

local function Get(cvar)
	local ok, value = pcall(GetCVar, cvar);
	if ok then
		return value;
	end
end

if ( not VideoOptionsFrame or not VideoOptionsEffectsPanel or Get(MASTER) == nil ) then
	return;
end

local panel = CreateFrame("Frame", "VideoOptionsCenturionGraphicsPanel", VideoOptionsFramePanelContainer);
panel.name = "Centurion Graphics";
panel.parent = VideoOptionsEffectsPanel.name;
panel:Hide();

local title = panel:CreateFontString(nil, "ARTWORK", "GameFontNormalLarge");
title:SetPoint("TOPLEFT", 16, -16);
title:SetText("Centurion Graphics");

local subtitle = panel:CreateFontString(nil, "ARTWORK", "GameFontHighlightSmall");
subtitle:SetPoint("TOPLEFT", title, "BOTTOMLEFT", 0, -8);
subtitle:SetPoint("RIGHT", panel, "RIGHT", -24, 0);
subtitle:SetJustifyH("LEFT");
subtitle:SetJustifyV("TOP");
subtitle:SetHeight(24);
subtitle:SetText("Centurion's own lighting and image effects, on top of the game's. Every change takes effect at once.");

local checks, sliders = {}, {};

local function SyncGlow()
	local ours = Get(MASTER) == "1" and Get("centurionBloom") == "1";
	SetCVar("ffxGlow", ours and "0" or "1");
end

local function Check(name, cvar, label, tip, anchor, x, y, glow)
	local check = CreateFrame("CheckButton", "VideoOptionsCenturionGraphics"..name, panel,
		"OptionsCheckButtonTemplate");
	check:SetPoint("TOPLEFT", anchor, "BOTTOMLEFT", x, y);
	_G[check:GetName().."Text"]:SetText(label);
	check.tooltipText = tip;
	check.cvar = cvar;
	check:SetScript("OnClick", function(self)
		local on = self:GetChecked() and true or false;
		PlaySound(on and "igMainMenuOptionCheckBoxOn" or "igMainMenuOptionCheckBoxOff");
		SetCVar(cvar, on and "1" or "0");
		if ( glow ) then
			SyncGlow();
		end
		panel.refresh(panel);
	end);
	tinsert(checks, check);
	return check;
end

local function Slider(name, cvar, label, tip, lo, hi, step, anchor, x, y)
	local slider = CreateFrame("Slider", "VideoOptionsCenturionGraphics"..name, panel, "OptionsSliderTemplate");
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

-- Master switch
local master = Check("Master", MASTER, "Centurion graphics",
	"Switches every effect on this page on or off.\n\n"..
	"Needs Direct3D 9 (not d3d9ex) and Multisampling off: the anti-aliasing below takes its place.",
	subtitle, -2, -10, true);

-- Left column: lighting, then edges
local lighting = panel:CreateFontString(nil, "ARTWORK", "GameFontNormal");
lighting:SetPoint("TOPLEFT", master, "BOTTOMLEFT", 2, -14);
lighting:SetText("Lighting");

local ao = Check("AmbientOcclusion", "centurionAO", "Ambient occlusion",
	"Soft shadows where things meet: corners, under ledges, around feet.", lighting, -2, -6);
local sun = Check("SunShadows", "centurionSunShadows", "Sun shadows",
	"Sharp shadows from the sun and moon, cast by everything nearby, in place of the game's own.\n\n"..
	"Off gives the game's own shadows back.", ao, 0, -2);
local contact = Check("ContactShadows", "centurionContactShadows", "Contact shadows",
	"Fine shadows from small details the sun shadows are too coarse for.", sun, 0, -2);

local edges = panel:CreateFontString(nil, "ARTWORK", "GameFontNormal");
edges:SetPoint("TOPLEFT", contact, "BOTTOMLEFT", 2, -14);
edges:SetText("Edges");

local aa = Check("AntiAlias", "centurionAntiAlias", "Anti-aliasing",
	"Smooth edges instead of jagged ones. The text and icons of the interface are never blurred.", edges, -2, -6);
local sharpen = Check("Sharpen", "centurionSharpen", "Sharpening",
	"Crisper textures, without bright or dark outlines around edges.", aa, 0, -2);
local sharpenAmount = Slider("SharpenAmount", "centurionSharpenAmount", "Sharpening strength",
	"How strongly textures are sharpened.", 0, 1.5, 0.05, sharpen, 4, -18);

-- Right column: the look
local look = panel:CreateFontString(nil, "ARTWORK", "GameFontNormal");
look:SetPoint("TOPLEFT", lighting, "TOPLEFT", 200, 0);
look:SetText("Look");

local tone = Check("ToneMap", "centurionToneMap", "Filmic tone mapping",
	"A film-like curve: deeper shadows, brighter highlights, and bright light that rolls off to white "..
	"instead of clipping.", look, -2, -6);
local grade = Check("ColorGrade", "centurionColorGrade", "Color grading",
	"Colours follow each zone's own light: shadows take on the sky's colour and lit areas the sun's, "..
	"so Duskwood looks cold, Tanaris warm, and night blue.", tone, 0, -2);
local exposure = Check("AutoExposure", "centurionAutoExposure", "Auto exposure",
	"Your eyes adjust: stepping into a dark cave starts dim and opens up, stepping out into the sun "..
	"starts bright and settles.", grade, 0, -2);
local bloom = Check("Bloom", "centurionBloom", "Bloom",
	"Bright light glows softly into its surroundings, wide and layered.\n\n"..
	"Takes the place of the game's Full-Screen Glow, which it switches off (and back on when you turn Bloom off).",
	exposure, 0, -2, true);
local bloomAmount = Slider("BloomAmount", "centurionBloomAmount", "Bloom strength",
	"How strongly bright light glows.", 0, 1.5, 0.05, bloom, 4, -18);

-- View distance: this slider IS the game's farclip (the same setting as
-- Effects > View Distance), not a copy. The DLL raises the engine's cap
-- (gfxoptions.cpp, [View] MaxDistance), and GetCVarMax reports the raised cap,
-- so the range follows whatever the DLL allows. Not part of the master switch:
-- it is the game's own setting, only with a longer reach.
local FARCLIP_MIN = 177;
local function FarclipMax()
	local ok, value = pcall(GetCVarMax, "farclip");
	value = ok and tonumber(value) or nil;
	if ( not value or value < 1277 ) then
		value = 1277;
	end
	return value;
end

local view = panel:CreateFontString(nil, "ARTWORK", "GameFontNormal");
view:SetPoint("TOPLEFT", bloomAmount, "BOTTOMLEFT", -2, -26);
view:SetText("View");

local distance = CreateFrame("Slider", "VideoOptionsCenturionGraphicsViewDistance", panel, "OptionsSliderTemplate");
distance:SetWidth(160);
distance:SetPoint("TOPLEFT", view, "BOTTOMLEFT", 2, -18);
distance.tooltipText = "How far you can see. The same setting as Effects > View Distance, but it reaches "..
	"twice as far.\n\nFarther costs frame rate and memory, most of all in big open zones.";
_G[distance:GetName().."Low"]:SetText("Near");
_G[distance:GetName().."High"]:SetText("Far");
local distanceText = _G[distance:GetName().."Text"];
local function DistanceLabel(value)
	distanceText:SetText(format("View distance: %d yd", value));
end
distance:SetScript("OnValueChanged", function(self, value)
	value = math.floor(value + 0.5);
	DistanceLabel(value);
	if ( not self.loading ) then
		SetCVar("farclip", tostring(value));
	end
end);

-- The game's own slider stops at 1277; give it the same reach, or pressing
-- Okay on Effects would pull a longer distance back to 1277.
local function WidenStockSlider()
	local stock = VideoOptionsEffectsPanelViewDistance;
	if ( stock ) then
		local lo = stock:GetMinMaxValues();
		local hi = FarclipMax();
		stock:SetMinMaxValues(lo, hi);
		stock:SetValueStep((hi - lo) / 10);
	end
end

-- Everything but the master switch follows it; a slider follows its box too.
local function Refresh(self)
	local on = Get(MASTER) == "1";
	for _, check in ipairs(checks) do
		check:SetChecked(Get(check.cvar) == "1");
		if ( check ~= master ) then
			if ( on ) then
				BlizzardOptionsPanel_CheckButton_Enable(check, true);
			else
				BlizzardOptionsPanel_CheckButton_Disable(check);
			end
		end
	end
	local owners = { [sharpenAmount] = sharpen, [bloomAmount] = bloom };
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
	local hi = FarclipMax();
	distance.loading = true;
	distance:SetMinMaxValues(FARCLIP_MIN, hi);
	distance:SetValueStep((hi - FARCLIP_MIN) / 20);
	local value = tonumber(Get("farclip")) or FARCLIP_MIN;
	distance:SetValue(value);
	DistanceLabel(math.floor(math.min(math.max(value, FARCLIP_MIN), hi) + 0.5));
	distance.loading = nil;
end

local DEFAULTS = {
	centurionAO = "1", centurionSunShadows = "1", centurionContactShadows = "1",
	centurionAntiAlias = "1", centurionSharpen = "1", centurionSharpenAmount = "0.60",
	centurionToneMap = "1", centurionColorGrade = "1", centurionAutoExposure = "1",
	centurionBloom = "1", centurionBloomAmount = "0.50",
};

-- Changes apply at once, so Okay and Cancel have nothing to do; Defaults puts
-- the effects back to how they ship (the master switch is left as it is).
panel.okay = function() end;
panel.cancel = function() end;
panel.refresh = Refresh;
panel.default = function(self)
	for cvar, value in pairs(DEFAULTS) do
		pcall(SetCVar, cvar, value);
	end
	SyncGlow();
	Refresh(self);
end;
panel:SetScript("OnShow", Refresh);

OptionsFrame_AddCategory(VideoOptionsFrame, panel);

-- Show the page in the list without the player having to open Effects' [+].
for _, category in ipairs(VideoOptionsFrame.categoryList) do
	if ( category == VideoOptionsEffectsPanel ) then
		category.collapsed = false;
	elseif ( category.parent == VideoOptionsEffectsPanel.name ) then
		category.hidden = false;
	end
end
VideoOptionsFrame.categoryFrame:update();

-- A player who had Centurion graphics on before Bloom existed still has the
-- game's glow on: take it off once at login while both of ours are on.
local login = CreateFrame("Frame");
login:RegisterEvent("PLAYER_ENTERING_WORLD");
login:SetScript("OnEvent", function(self)
	self:UnregisterAllEvents();
	WidenStockSlider();
	if ( Get(MASTER) == "1" and Get("centurionBloom") == "1" ) then
		SetCVar("ffxGlow", "0");
	end
end);
