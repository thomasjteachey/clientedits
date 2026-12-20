-- CENTURION: the switch for the World / Tournament / Bot marker over names.
--
-- The marker itself is drawn by the client tweaks (dinput8.dll, src/nametag.cpp)
-- from a hidden aura the realm gives every player. The DLL registers one CVar,
-- centurionNameTags, and remembers its value in AnimSpeedFix.ini, so this panel
-- only has to flip it. It lives under Interface > Game > Centurion.
--
-- A client without the DLL has no such CVar; the box is then shown greyed out
-- rather than pretending to do something.
--
-- Below it: the outline around your target and the unit under the cursor
-- (centurionOutline, src/postfx.cpp), on Video > Centurion Graphics > Image
-- until 2026-12-20.

local CVAR = "centurionNameTags";

local function CenturionNameTags_Get()
	local ok, value = pcall(GetCVar, CVAR);
	if ( ok ) then
		return value;
	end
	return nil;
end

local panel = CreateFrame("Frame", "CenturionOptionsPanel", UIParent);
panel.name = "Centurion";
panel:Hide();

local title = panel:CreateFontString(nil, "ARTWORK", "GameFontNormalLarge");
title:SetPoint("TOPLEFT", 16, -16);
title:SetText("Centurion");

local subtitle = panel:CreateFontString(nil, "ARTWORK", "GameFontHighlightSmall");
subtitle:SetPoint("TOPLEFT", title, "BOTTOMLEFT", 0, -8);
subtitle:SetPoint("RIGHT", panel, "RIGHT", -32, 0);
subtitle:SetJustifyH("LEFT");
subtitle:SetText("Options for the Centurion client.");

local check = CreateFrame("CheckButton", "CenturionNameTagsCheck", panel, "InterfaceOptionsCheckButtonTemplate");
check:SetPoint("TOPLEFT", subtitle, "BOTTOMLEFT", -2, -16);
CenturionNameTagsCheckText:SetText("Show |cff73bfffWorld|r, |cffff9933Tournament|r and |cffb266ffBot|r above player names");

local note = panel:CreateFontString(nil, "ARTWORK", "GameFontDisableSmall");
note:SetPoint("TOPLEFT", check, "BOTTOMLEFT", 26, -2);
note:SetPoint("RIGHT", panel, "RIGHT", -32, 0);
note:SetJustifyH("LEFT");
note:SetJustifyV("TOP");
note:SetHeight(24); -- a FontString only wraps when it has a height

-- Fixes to the game itself (src/exefixes.cpp, from St0ny's AIO patcher), one
-- box each, between the name markers and the outline (Combo points anchors
-- under the outline, so it stays last). Each CVar is the DLL's; without it the
-- box is greyed out.
local FIXES = {
	{ "centurionSolidZoom", "CenturionSolidZoomCheck", "Keep your character solid when the camera is close",
	  "Your character no longer fades away when you bring the camera right up to it." },
	{ "centurionHDPortraits", "CenturionHDPortraitsCheck", "HD portraits",
	  "The faces in the unit frames (yours, your target's, your party's) are drawn four times sharper.\n\n"..
	  "Takes effect the next time you start the game." },
	{ "centurionHDFonts", "CenturionHDFontsCheck", "HD fonts",
	  "All text (chat, tooltips, names, damage numbers) stays sharp at any size and interface scale. "..
	  "Uses Lexara by Stormhand.\n\nTakes effect the next time you start the game." },
	{ "centurionIconSnap", "CenturionIconSnapCheck", "Sharp icons in text",
	  "Icons inside text (raid markers, coins, quest marks) sit on whole pixels, so they stay crisp "..
	  "instead of blurring at some interface scales." },
};
local fixAnchor, fixY = check, -36;
for _, fix in ipairs(FIXES) do
	local box = CreateFrame("CheckButton", fix[2], panel, "InterfaceOptionsCheckButtonTemplate");
	box:SetPoint("TOPLEFT", fixAnchor, "BOTTOMLEFT", 0, fixY);
	_G[fix[2].."Text"]:SetText(fix[3]);
	box.tooltipText = fix[4];
	box.cvar = fix[1];
	box:SetScript("OnClick", function(self)
		local on = self:GetChecked() and "1" or "0";
		SetCVar(self.cvar, on);
		PlaySound(on == "1" and "igMainMenuOptionCheckBoxOn" or "igMainMenuOptionCheckBoxOff");
	end);
	fix.box = box;
	fixAnchor, fixY = box, -2;
end

local OUTLINE = "centurionOutline";
local outline = CreateFrame("CheckButton", "CenturionOutlineCheck", panel, "InterfaceOptionsCheckButtonTemplate");
outline:SetPoint("TOPLEFT", fixAnchor, "BOTTOMLEFT", 0, -8);
CenturionOutlineCheckText:SetText("Outline your target and the unit under the cursor");

local outlineNote = panel:CreateFontString(nil, "ARTWORK", "GameFontDisableSmall");
outlineNote:SetPoint("TOPLEFT", outline, "BOTTOMLEFT", 26, -2);
outlineNote:SetPoint("RIGHT", panel, "RIGHT", -32, 0);
outlineNote:SetJustifyH("LEFT");
outlineNote:SetJustifyV("TOP");
outlineNote:SetHeight(24);

outline:SetScript("OnClick", function(self)
	local on = self:GetChecked() and "1" or "0";
	SetCVar(OUTLINE, on);
	PlaySound(on == "1" and "igMainMenuOptionCheckBoxOn" or "igMainMenuOptionCheckBoxOff");
end);

check:SetScript("OnClick", function(self)
	local on = self:GetChecked() and "1" or "0";
	SetCVar(CVAR, on);
	if ( on == "1" ) then
		PlaySound("igMainMenuOptionCheckBoxOn");
	else
		PlaySound("igMainMenuOptionCheckBoxOff");
	end
end);

panel:SetScript("OnShow", function()
	local value = CenturionNameTags_Get();
	if ( value == nil ) then
		check:SetChecked(false);
		check:Disable();
		CenturionNameTagsCheckText:SetFontObject("GameFontDisable");
		note:SetText("Needs the Centurion client tweaks (dinput8.dll), which this client is not running.");
	else
		check:Enable();
		CenturionNameTagsCheckText:SetFontObject("GameFontHighlight");
		check:SetChecked(value ~= "0");
		note:SetText("Which kind of character each player is. Takes effect at once and is remembered.");
	end
	for _, fix in ipairs(FIXES) do
		local ok, v = pcall(GetCVar, fix[1]);
		local text = _G[fix[2].."Text"];
		if ( not ok or v == nil ) then
			fix.box:SetChecked(false);
			fix.box:Disable();
			text:SetFontObject("GameFontDisable");
		else
			fix.box:Enable();
			text:SetFontObject("GameFontHighlight");
			fix.box:SetChecked(v ~= "0");
		end
	end
	local ok, value = pcall(GetCVar, OUTLINE);
	if ( not ok or value == nil ) then
		outline:SetChecked(false);
		outline:Disable();
		CenturionOutlineCheckText:SetFontObject("GameFontDisable");
		outlineNote:SetText("Needs the Centurion client tweaks (dinput8.dll), which this client is not running.");
	else
		outline:Enable();
		CenturionOutlineCheckText:SetFontObject("GameFontHighlight");
		outline:SetChecked(value ~= "0");
		outlineNote:SetText("A thin line around them, on the parts you can see (never through walls). "..
			"Needs Centurion graphics on (Video Options).");
	end
end);

-- No addon name on purpose: from secure FrameXML that files the page with
-- Blizzard's own, under the Game tab (InterfaceOptions_AddCategory, `issecure()
-- and not addOn`). Passing one would move it to the AddOns tab.
InterfaceOptions_AddCategory(panel);
