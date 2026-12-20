-- CenturionGraphics.lua: Video Options > Centurion Graphics, the pages for every
-- Centurion graphics change made by the client-tweaks DLL. A top-level entry of
-- its own, listed right below Effects, with subpages:
--
--   Centurion Graphics   the master switch, view distance, grass and detail
--     Lighting           ambient occlusion, sun and contact shadows, bounced and point lights (src/lighting.cpp),
--                        sun shafts (src/atmosphere.cpp)
--     Image              edges, render scale, the look of the frame (src/postfx.cpp)
--     World              water, fog, weather (CenturionWorld.lua, loaded after this file)
--     Sky                sky, clouds, distance haze (CenturionSky.lua, loaded after World)
--
-- Each control is a CVar the DLL registers (centurionGraphics in lighting.cpp,
-- the rest in gfxoptions.cpp) before FrameXML loads. The DLL reads them every
-- 250 ms and saves them to AnimSpeedFix.ini, so every change acts at once: no
-- Okay/Apply, no restart. On a client without the DLL, GetCVar raises for the
-- unknown names, and no page is added at all.
--
-- Bloom replaces the game's own Full-Screen Glow: while Centurion graphics and
-- Bloom are both on, ffxGlow is off; switching either off turns the glow back
-- on, so the two never stack and turning ours off never leaves the game bare.
--
-- A page's area is 413 x 428 (OptionsFrameTemplate): two columns 200 apart.
-- CenturionGraphics_NewPage (below) is shared with CenturionWorld.lua: a new
-- subpage is NewPage + Check/Slider calls + its DEFAULTS.

local MASTER = "centurionGraphics";
local PARENT = "Centurion Graphics";

local function Get(cvar)
	local ok, value = pcall(GetCVar, cvar);
	if ok then
		return value;
	end
end

if ( not VideoOptionsFrame or Get(MASTER) == nil ) then
	return;
end

local function SyncGlow()
	local ours = Get(MASTER) == "1" and Get("centurionBloom") == "1";
	SetCVar("ffxGlow", ours and "0" or "1");
end

-- A page: title, subtitle, its own checkboxes and sliders. Everything but the
-- master switch follows the master switch; a slider also follows its box
-- (page.owners[slider]). defaults = { cvar = value } for its Defaults button.
function CenturionGraphics_NewPage(frameName, name, parent, titleText, subtitleText, defaults)
	local page = CreateFrame("Frame", frameName, VideoOptionsFramePanelContainer);
	page.name = name;
	page.parent = parent;
	page:Hide();
	page.checks, page.sliders, page.owners = {}, {}, {};

	local title = page:CreateFontString(nil, "ARTWORK", "GameFontNormalLarge");
	title:SetPoint("TOPLEFT", 16, -16);
	title:SetText(titleText);
	local subtitle = page:CreateFontString(nil, "ARTWORK", "GameFontHighlightSmall");
	subtitle:SetPoint("TOPLEFT", title, "BOTTOMLEFT", 0, -8);
	subtitle:SetPoint("RIGHT", page, "RIGHT", -24, 0);
	subtitle:SetJustifyH("LEFT");
	subtitle:SetJustifyV("TOP");
	subtitle:SetHeight(24);
	subtitle:SetText(subtitleText);
	page.subtitle = subtitle;

	function page:Header(text, anchor, x, y)
		local header = self:CreateFontString(nil, "ARTWORK", "GameFontNormal");
		header:SetPoint("TOPLEFT", anchor, anchor == self and "TOPLEFT" or "BOTTOMLEFT", x, y);
		header:SetText(text);
		return header;
	end

	function page:Check(name, cvar, label, tip, anchor, x, y, onClick)
		local check = CreateFrame("CheckButton", "VideoOptionsCenturionGraphics"..name, self,
			"OptionsCheckButtonTemplate");
		check:SetPoint("TOPLEFT", anchor, "BOTTOMLEFT", x, y);
		_G[check:GetName().."Text"]:SetText(label);
		check.tooltipText = tip;
		check.cvar = cvar;
		check:SetScript("OnClick", function(box)
			local on = box:GetChecked() and true or false;
			PlaySound(on and "igMainMenuOptionCheckBoxOn" or "igMainMenuOptionCheckBoxOff");
			SetCVar(cvar, on and "1" or "0");
			if ( onClick ) then
				onClick();
			end
			self.refresh(self);
		end);
		tinsert(self.checks, check);
		return check;
	end

	function page:Slider(name, cvar, label, tip, lo, hi, step, owner, x, y)
		local slider = CreateFrame("Slider", "VideoOptionsCenturionGraphics"..name, self, "OptionsSliderTemplate");
		slider:SetWidth(160);
		slider:SetPoint("TOPLEFT", owner, "BOTTOMLEFT", x, y);
		slider:SetMinMaxValues(lo, hi);
		slider:SetValueStep(step);
		slider.tooltipText = tip;
		slider.cvar = cvar;
		_G[slider:GetName().."Low"]:SetText("Low");
		_G[slider:GetName().."High"]:SetText("High");
		_G[slider:GetName().."Text"]:SetText(label);
		slider:SetScript("OnValueChanged", function(bar, value)
			value = math.floor(value / step + 0.5) * step;
			if ( not bar.loading ) then
				SetCVar(cvar, format("%.2f", value));
			end
		end);
		tinsert(self.sliders, slider);
		self.owners[slider] = owner;
		return slider;
	end

	page.refresh = function(self)
		local on = Get(MASTER) == "1";
		for _, check in ipairs(self.checks) do
			check:SetChecked(Get(check.cvar) == "1");
			-- a box with .always set (a fix to the game itself) works without Centurion graphics
			if ( check.cvar ~= MASTER and not check.always ) then
				if ( on ) then
					BlizzardOptionsPanel_CheckButton_Enable(check, true);
				else
					BlizzardOptionsPanel_CheckButton_Disable(check);
				end
			end
		end
		for _, slider in ipairs(self.sliders) do
			slider.loading = true;
			slider:SetValue(tonumber(Get(slider.cvar)) or 0);
			slider.loading = nil;
			local owner = self.owners[slider];
			if ( on and (owner.cvar == MASTER or owner:GetChecked()) ) then
				BlizzardOptionsPanel_Slider_Enable(slider);
			else
				BlizzardOptionsPanel_Slider_Disable(slider);
			end
		end
		if ( self.extraRefresh ) then
			self:extraRefresh();
		end
	end;
	-- Changes apply at once, so Okay and Cancel have nothing to do; Defaults puts
	-- the page back to how it ships (the master switch is left as it is).
	page.okay = function() end;
	page.cancel = function() end;
	page.default = function(self)
		for cvar, value in pairs(defaults or {}) do
			pcall(SetCVar, cvar, value);
		end
		if ( self.afterDefault ) then
			self:afterDefault();
		end
		self.refresh(self);
	end;
	page:SetScript("OnShow", page.refresh);
	return page;
end

-- Show the subpages in the list without the player having to open the [+].
function CenturionGraphics_ShowInList()
	for _, category in ipairs(VideoOptionsFrame.categoryList) do
		if ( category.name == PARENT ) then
			category.collapsed = false;
		elseif ( category.parent == PARENT ) then
			category.hidden = false;
		end
	end
	VideoOptionsFrame.categoryFrame:update();
end

-- ------------------------------------------------ Centurion Graphics (top level)
local main = CenturionGraphics_NewPage("VideoOptionsCenturionGraphicsPanel", PARENT, nil, "Centurion Graphics",
	"Centurion's own lighting and image effects, on top of the game's. Every change takes effect at once.");

local master = main:Check("Master", MASTER, "Centurion graphics",
	"Switches every Centurion effect on or off: Lighting, Image and World.\n\n"..
	"Needs Direct3D 9 (not d3d9ex) and Multisampling off: the anti-aliasing (Image) takes its place.",
	main.subtitle, -2, -10, SyncGlow);

local pages = main:Header("Pages", master, 2, -14);
local guide = main:CreateFontString(nil, "ARTWORK", "GameFontHighlightSmall");
guide:SetPoint("TOPLEFT", pages, "BOTTOMLEFT", 0, -6);
guide:SetPoint("RIGHT", main, "RIGHT", -24, 0);
guide:SetJustifyH("LEFT");
guide:SetJustifyV("TOP");
guide:SetHeight(78);
guide:SetText("|cffffd100Lighting|r  sun and contact shadows, sun shafts, ambient occlusion, bounced and point lights\n"..
	"|cffffd100Image|r  anti-aliasing, sharpening, tone mapping, color grading, exposure, bloom\n"..
	"|cffffd100World|r  realistic water, height fog, ground mist, soft particles, rain and snow\n"..
	"|cffffd100Sky|r  a glowing sky in each zone's colors, clouds, distance haze");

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

local view = main:Header("View", guide, 0, -10);
local distance = CreateFrame("Slider", "VideoOptionsCenturionGraphicsViewDistance", main, "OptionsSliderTemplate");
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
-- These sliders share their CVars with the Effects page, and Effects keeps the
-- value each one had when the window opened: its Okay and Cancel write that value
-- back to the CVar for every control the player did not touch there (stock
-- VideoOptionsPanel_Okay/_Cancel). So whenever ours changes a CVar, Effects has
-- to take the new value as its own, or closing the window undoes the change.
local function SyncStock(stockName, value)
	local stock = _G["VideoOptionsEffectsPanel"..stockName];
	if ( stock ) then
		stock.value = value;
		stock.newValue = nil;
	end
end

distance:SetScript("OnValueChanged", function(self, value)
	value = math.floor(value + 0.5);
	DistanceLabel(value);
	if ( not self.loading ) then
		SetCVar("farclip", tostring(value));
		SyncStock("ViewDistance", value);
	end
end);

-- Ground clutter and object detail: also the game's own CVars, like the view
-- distance, with a longer reach (gfxoptions.cpp raises the engine's limits; the
-- density limit of 256 is the engine's own, the stock slider just stops at 64).
-- { slider, cvar, lowest, highest, step, label, format, stock Effects slider }
local DETAIL = {
	{ name = "GrassDensity", cvar = "groundEffectDensity", lo = 16, hi = 256, step = 8,
	  label = "Grass density: %d", stock = "ClutterDensity",
	  tip = "How much grass, flowers and pebbles cover the ground. The game's own slider stops at 64.",
	  anchor = view, x = 202, y = -18 },
	{ name = "GrassDistance", cvar = "groundEffectDist", lo = 70, hi = 300, step = 10,
	  label = "Grass distance: %d yd", stock = "ClutterRadius",
	  tip = "How far away grass is drawn. The game's own slider stops at 140 yards.",
	  anchor = view, x = 202, y = -66 },
	{ name = "ObjectDetail", cvar = "environmentDetail", lo = 0.5, hi = 3, step = 0.25,
	  label = "Object detail: %d%%", scale = 100, stock = "EnvironmentDetail",
	  tip = "How far away small objects and scenery stay visible. The game's own slider stops at 150%.",
	  anchor = view, x = 2, y = -66 },
};

local function DetailLabel(entry, value)
	_G[entry.slider:GetName().."Text"]:SetText(format(entry.label, value * (entry.scale or 1) + 0.5));
end

for _, entry in ipairs(DETAIL) do
	local slider = CreateFrame("Slider", "VideoOptionsCenturionGraphics"..entry.name, main, "OptionsSliderTemplate");
	slider:SetWidth(160);
	slider:SetPoint("TOPLEFT", entry.anchor, "BOTTOMLEFT", entry.x, entry.y);
	slider:SetMinMaxValues(entry.lo, entry.hi);
	slider:SetValueStep(entry.step);
	slider.tooltipText = entry.tip.."\n\nMore costs frame rate and memory.";
	_G[slider:GetName().."Low"]:SetText("Low");
	_G[slider:GetName().."High"]:SetText("High");
	entry.slider = slider;
	slider:SetScript("OnValueChanged", function(self, value)
		value = math.floor(value / entry.step + 0.5) * entry.step;
		DetailLabel(entry, value);
		if ( not self.loading ) then
			SetCVar(entry.cvar, tostring(value));
			SyncStock(entry.stock, value);
		end
	end);
end

-- The game's own sliders stop short (view distance 1277, grass 64 and 140,
-- detail 150%); give them the same reach so they can show a longer setting.
-- (Below DETAIL: a function above it would see DETAIL as an unset global.)
local function WidenStockSlider()
	local stock = VideoOptionsEffectsPanelViewDistance;
	if ( stock ) then
		local lo = stock:GetMinMaxValues();
		local hi = FarclipMax();
		stock:SetMinMaxValues(lo, hi);
		stock:SetValueStep((hi - lo) / 10);
	end
	for _, entry in ipairs(DETAIL) do
		local slider = _G["VideoOptionsEffectsPanel"..entry.stock];
		if ( slider ) then
			local lo = slider:GetMinMaxValues();
			slider:SetMinMaxValues(lo, entry.hi);
		end
	end
end

local function DetailRefresh()
	for _, entry in ipairs(DETAIL) do
		local value = tonumber(Get(entry.cvar)) or entry.lo;
		entry.slider.loading = true;
		entry.slider:SetValue(value);
		DetailLabel(entry, math.min(math.max(value, entry.lo), entry.hi));
		entry.slider.loading = nil;
	end
end

function main:extraRefresh()
	DetailRefresh();
	local hi = FarclipMax();
	distance.loading = true;
	distance:SetMinMaxValues(FARCLIP_MIN, hi);
	distance:SetValueStep((hi - FARCLIP_MIN) / 20);
	local value = tonumber(Get("farclip")) or FARCLIP_MIN;
	distance:SetValue(value);
	DistanceLabel(math.floor(math.min(math.max(value, FARCLIP_MIN), hi) + 0.5));
	distance.loading = nil;
end

-- ------------------------------------------------------------------- Lighting
local lighting = CenturionGraphics_NewPage("VideoOptionsCenturionLightingPanel", "Lighting", PARENT, "Lighting",
	"Shadows, light and surface detail from the sun, the moon, torches, fires and spells.",
	{ centurionAO = "1", centurionSunShadows = "1", centurionContactShadows = "1",
	  centurionShadowQuality = "3.00", centurionGI = "1", centurionMaterials = "1",
	  centurionPointLights = "1", centurionPointLightStrength = "0.90",
	  centurionMaterialBumps = "0.15", centurionMaterialShine = "2.00", centurionLightsStay = "1",
	  centurionVolumetrics = "1", centurionVolumetricStrength = "1.00" });

local shadows = lighting:Header("Shadows", lighting.subtitle, 0, -14);
local ao = lighting:Check("AmbientOcclusion", "centurionAO", "Ambient occlusion",
	"Soft shadows where things meet: corners, under ledges, around feet.", shadows, -2, -6);
local sun = lighting:Check("SunShadows", "centurionSunShadows", "Sun shadows",
	"Sharp shadows from the sun and moon, cast by everything nearby, in place of the game's own.\n\n"..
	"Off gives the game's own shadows back.", ao, 0, -2);
local contact = lighting:Check("ContactShadows", "centurionContactShadows", "Contact shadows",
	"Fine shadows from small details the sun shadows are too coarse for.", sun, 0, -2);
local shadowLast, shadowLastIsSlider = contact, false;   -- the left column's last control
-- Sun shadow quality (lighting.cpp): 1 Low, 2 High, 3 Ultra. Only on a DLL that
-- registers it.
if ( Get("centurionShadowQuality") ) then
	local QUALITY = { "Low", "High", "Ultra" };
	local quality = lighting:Slider("ShadowQuality", "centurionShadowQuality", "Sun shadow quality",
		"Low: sharp shadows out to 150 yards.\n\n"..
		"High: shadows soften the farther they fall from what casts them, and hills still shade the land out "..
		"to 500 yards.\n\n"..
		"Ultra: sharper and softer, out to 900 yards, with distant buildings and trees too.\n\n"..
		"Higher costs frame rate and memory.", 1, 3, 1, sun, 4, -48);
	_G[quality:GetName().."High"]:SetText("Ultra");
	quality:HookScript("OnValueChanged", function(self, value)
		_G[self:GetName().."Text"]:SetText("Sun shadow quality: "..(QUALITY[math.floor(value + 0.5)] or "High"));
	end);
	shadowLast, shadowLastIsSlider = quality, true;
end

-- Left column, under the shadows: sun shafts and the glow round lights
-- (atmosphere.cpp), on a DLL that has them. The beams are cut by the sun shadow
-- map and the glow comes from the point lights, so they sit with those; they
-- were on the World page (Air) until 2026-12-20.
if ( Get("centurionVolumetrics") ) then
	local shaftsHeader = lighting:Header("Light in the air", shadows, 0, 0);
	shaftsHeader:ClearAllPoints();
	if ( shadowLastIsSlider ) then
		shaftsHeader:SetPoint("TOPLEFT", shadowLast, "BOTTOMLEFT", -2, -26);
	else
		shaftsHeader:SetPoint("TOPLEFT", shadowLast, "BOTTOMLEFT", 2, -14);
	end
	local shafts = lighting:Check("Volumetrics", "centurionVolumetrics", "Sun shafts and glow",
		"Beams of sunlight through trees and past towers and ridges, and torches and spells glowing "..
		"in the air around them.\n\nThe beams need Sun shadows, the glow needs Point lights.", shaftsHeader, -2, -6);
	lighting:Slider("VolumetricStrength", "centurionVolumetricStrength", "Shaft strength",
		"How bright the beams of sunlight and the glow around lights are.", 0, 2, 0.05, shafts, 4, -18);
end

-- Right column: bounce light and point lights (lighting.cpp), on a DLL that has
-- them. Point lights lived on the World page until 2026-12-20.
local lightLast = nil;          -- the right column's last control
local lightLastIsSlider = false;
local HAS_GI, HAS_POINT = Get("centurionGI") ~= nil, Get("centurionPointLights") ~= nil;
if ( HAS_GI or HAS_POINT ) then
	local light = lighting:Header("Light", shadows, 200, 0);
	light:ClearAllPoints();
	light:SetPoint("TOPLEFT", shadows, "TOPLEFT", 200, 0);
	local anchor, x, y = light, -2, -6;
	if ( HAS_GI ) then
		lightLast = lighting:Check("BounceLight", "centurionGI", "Bounced light",
			"Light bounces: a sunlit wall warms the ground beside it, and colours carry onto what stands near them.\n\n"..
			"Costs some frame rate.", light, -2, -6);
		anchor, x, y = lightLast, 0, -2;
	end
	if ( HAS_POINT ) then
		local point = lighting:Check("PointLights", "centurionPointLights", "Point lights",
			"Torches, braziers, lamps, fires and spells light the ground, walls and everyone near them, "..
			"pixel by pixel, in their own colour.\n\nCosts some frame rate.", anchor, x, y);
		lightLast = lighting:Slider("PointLightStrength", "centurionPointLightStrength", "Light strength",
			"How brightly torches, fires and spells light what is around them.", 0, 2, 0.05, point, 4, -18);
		lightLastIsSlider = true;
	end
end

-- Right column, under the lights: lights that stay on while their torch is
-- off-screen (exefixes.cpp, from St0ny's patcher), on a DLL that has it. A fix
-- to the game itself, so it works with Centurion graphics off too.
if ( Get("centurionLightsStay") ) then
	local tip = "A torch, brazier or spell keeps lighting the people and things beside it when you turn "..
		"the camera away from it, instead of switching off the moment it leaves the screen.";
	local stay;
	if ( lightLast ) then
		stay = lighting:Check("LightsStay", "centurionLightsStay", "Lights stay on", tip, lightLast,
			lightLastIsSlider and -4 or 0, lightLastIsSlider and -20 or -2);
	else
		local light = lighting:Header("Light", shadows, 200, 0);
		light:ClearAllPoints();
		light:SetPoint("TOPLEFT", shadows, "TOPLEFT", 200, 0);
		stay = lighting:Check("LightsStay", "centurionLightsStay", "Lights stay on", tip, light, -2, -6);
	end
	stay.always = true;
	lightLast, lightLastIsSlider = stay, false;
end

-- Right column, below it: surface detail and sheen (materials.cpp), on a DLL
-- that has it.
if ( Get("centurionMaterials") ) then
	local surfaces = lighting:Header("Surfaces", shadows, 200, 0);
	surfaces:ClearAllPoints();
	if ( lightLast and lightLastIsSlider ) then
		surfaces:SetPoint("TOPLEFT", lightLast, "BOTTOMLEFT", -2, -26);
	elseif ( lightLast ) then
		surfaces:SetPoint("TOPLEFT", lightLast, "BOTTOMLEFT", 2, -14);
	else
		surfaces:SetPoint("TOPLEFT", shadows, "TOPLEFT", 200, 0);
	end
	local detail = lighting:Check("Materials", "centurionMaterials", "Surface detail",
		"Stone, bark, cobbles, scales and cloth catch the light pixel by pixel: their grooves shade, their "..
		"edges light up, and smooth surfaces shine in the sun.\n\n"..
		"Off gives the game's own flat shading back.", surfaces, -2, -6);
	lighting:Slider("MaterialBumps", "centurionMaterialBumps", "Bump strength",
		"How deep the grooves and raised edges of surfaces look.", 0, 2, 0.05, detail, 4, -18);
	lighting:Slider("MaterialShine", "centurionMaterialShine", "Shine",
		"How strongly smooth surfaces shine where the sun catches them.", 0, 2, 0.05, detail, 4, -62);
	-- Texture normal maps (normalmaps.cpp) are part of Surface detail, with no
	-- box of their own since 2026-12-20 (always on).
end

-- ---------------------------------------------------------------------- Image
local image = CenturionGraphics_NewPage("VideoOptionsCenturionImagePanel", "Image", PARENT, "Image",
	"How the finished frame looks: its edges, its contrast and colour, and its glow.",
	{ centurionAntiAlias = "1", centurionSharpen = "1", centurionSharpenAmount = "1.50",
	  centurionToneMap = "1", centurionColorGrade = "1", centurionAutoExposure = "1",
	  centurionBloom = "1", centurionBloomAmount = "1.50",
	  centurionBrightness = "51.00", centurionContrast = "50.00",
	  centurionRenderScale = "100.00" });
image.afterDefault = SyncGlow;

-- Left column: edges
local edges = image:Header("Edges", image.subtitle, 0, -14);
local aa = image:Check("AntiAlias", "centurionAntiAlias", "Anti-aliasing",
	"Smooth edges instead of jagged ones. The text and icons of the interface are never blurred.", edges, -2, -6);
local sharpen = image:Check("Sharpen", "centurionSharpen", "Sharpening",
	"Crisper textures, without bright or dark outlines around edges.", aa, 0, -2);
image:Slider("SharpenAmount", "centurionSharpenAmount", "Sharpening strength",
	"How strongly textures are sharpened.", 0, 1.5, 0.05, sharpen, 4, -18);

-- Brightness and contrast have no box of their own: they follow the master
-- switch only, and 50 leaves the picture as drawn.
local brightness = image:Slider("Brightness", "centurionBrightness", "Brightness",
	"Lighter or darker. The middle leaves the picture as it is.", 0, 100, 1, sharpen, 4, -62);
local contrast = image:Slider("Contrast", "centurionContrast", "Contrast",
	"How far apart dark and light are. The middle leaves the picture as it is.", 0, 100, 1, sharpen, 4, -106);
image.owners[brightness], image.owners[contrast] = master, master;

-- Render scale (src/renderscale.cpp), on a DLL that has it: under Contrast.
if ( Get("centurionRenderScale") ) then
	local scale = image:Slider("RenderScale", "centurionRenderScale", "Render scale",
		"Draws the world smaller and scales it back up with AMD FidelityFX Super Resolution 1.0: more "..
		"frames per second for a slightly softer picture. The interface stays sharp.\n\n"..
		"100% is off. About 77% is hard to tell apart, 50% is the fastest.\n\n"..
		"With Sharpening on, its strength is used for the upscaled picture too.", 50, 100, 1, sharpen, 4, -150);
	_G[scale:GetName().."Low"]:SetText("50%");
	_G[scale:GetName().."High"]:SetText("100%");
	image.owners[scale] = master;
	scale:HookScript("OnValueChanged", function(self, value)
		_G[self:GetName().."Text"]:SetText(format("Render scale: %d%%", math.floor(value + 0.5)));
	end);
end

-- Right column: the look
local look = image:Header("Look", edges, 200, 0);
look:ClearAllPoints();
look:SetPoint("TOPLEFT", edges, "TOPLEFT", 200, 0);
local tone = image:Check("ToneMap", "centurionToneMap", "Filmic tone mapping",
	"A film-like curve: deeper shadows, brighter highlights, and bright light that rolls off to white "..
	"instead of clipping.", look, -2, -6);
local grade = image:Check("ColorGrade", "centurionColorGrade", "Color grading",
	"Colours follow each zone's own light: shadows take on the sky's colour and lit areas the sun's, "..
	"so Duskwood looks cold, Tanaris warm, and night blue.", tone, 0, -2);
local exposure = image:Check("AutoExposure", "centurionAutoExposure", "Auto exposure",
	"Your eyes adjust: stepping into a dark cave starts dim and opens up, stepping out into the sun "..
	"starts bright and settles.", grade, 0, -2);
local bloom = image:Check("Bloom", "centurionBloom", "Bloom",
	"Bright light glows softly into its surroundings, wide and layered.\n\n"..
	"Takes the place of the game's Full-Screen Glow, which it switches off (and back on when you turn Bloom off).",
	exposure, 0, -2, SyncGlow);
image:Slider("BloomAmount", "centurionBloomAmount", "Bloom strength",
	"How strongly bright light glows.", 0, 1.5, 0.05, bloom, 4, -18);

-- The target / mouseover outline moved to Interface > Game > Centurion
-- (CenturionNameTags.lua) on 2026-12-20.

-- Top level first (it lands right below Effects, the last stock entry), then its pages.
OptionsFrame_AddCategory(VideoOptionsFrame, main);
OptionsFrame_AddCategory(VideoOptionsFrame, lighting);
OptionsFrame_AddCategory(VideoOptionsFrame, image);
CenturionGraphics_ShowInList();

-- A player who had Centurion graphics on before Bloom existed still has the
-- game's glow on: take it off once at login while both of ours are on.
local login = CreateFrame("Frame");
login:RegisterEvent("PLAYER_ENTERING_WORLD");
login:SetScript("OnEvent", function(self)
	self:UnregisterAllEvents();
	WidenStockSlider();
	-- Centurion's defaults for the game's own view settings, once per install
	-- (the DLL keeps the flag in AnimSpeedFix.ini, [View] DefaultsApplied).
	if ( Get("centurionViewDefaults") == "0" ) then
		SetCVar("farclip", "1571");
		SetCVar("groundEffectDensity", "256");
		SetCVar("groundEffectDist", "300");
		SetCVar("environmentDetail", "3");
		SetCVar("centurionViewDefaults", "1");
	end
	if ( Get(MASTER) == "1" and Get("centurionBloom") == "1" ) then
		SetCVar("ffxGlow", "0");
	end
end);
