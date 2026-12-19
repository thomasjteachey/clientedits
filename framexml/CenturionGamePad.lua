-- CENTURION: the Gamepad page, under Interface > Game > Centurion.
--
-- Controller support lives in the client tweaks (dinput8.dll, src/gamepad.cpp).
-- The DLL registers the gamepad* CVars below when the world UI loads, polls
-- them and remembers every change in AnimSpeedFix.ini, so this page only reads
-- and writes CVars. Changes apply at once.
--
-- A client without the DLL has none of these CVars; the page then greys itself
-- out instead of pretending to do something.

local function GamePad_Get(cvar)
	local ok, value = pcall(GetCVar, cvar);
	if ( ok ) then
		return value;
	end
	return nil;
end

local panel = CreateFrame("Frame", "CenturionGamePadPanel", UIParent);
panel.name = "Gamepad";
panel.parent = "Centurion";
panel:Hide();

local title = panel:CreateFontString(nil, "ARTWORK", "GameFontNormalLarge");
title:SetPoint("TOPLEFT", 16, -16);
title:SetText("Gamepad");

local subtitle = panel:CreateFontString(nil, "ARTWORK", "GameFontHighlightSmall");
subtitle:SetPoint("TOPLEFT", title, "BOTTOMLEFT", 0, -8);
subtitle:SetPoint("RIGHT", panel, "RIGHT", -32, 0);
subtitle:SetJustifyH("LEFT");
subtitle:SetText("Play with an Xbox controller (PlayStation controllers through Steam Input or DS4Windows). Changes apply at once.");

local widgets = {};

-- ------------------------------------------------------------ checkboxes
local function MakeCheck(name, cvar, label, anchor, x, y)
	local check = CreateFrame("CheckButton", name, panel, "InterfaceOptionsCheckButtonTemplate");
	check:SetPoint("TOPLEFT", anchor, "BOTTOMLEFT", x, y);
	_G[name.."Text"]:SetText(label);
	check.cvar = cvar;
	check:SetScript("OnClick", function(self)
		local on = self:GetChecked() and "1" or "0";
		SetCVar(self.cvar, on);
		if ( on == "1" ) then
			PlaySound("igMainMenuOptionCheckBoxOn");
		else
			PlaySound("igMainMenuOptionCheckBoxOff");
		end
		panel.Refresh();
	end);
	check.Load = function(self)
		self:SetChecked(GamePad_Get(self.cvar) ~= "0");
	end;
	check.SetUsable = function(self, usable)
		if ( usable ) then
			self:Enable();
			_G[self:GetName().."Text"]:SetFontObject("GameFontHighlight");
		else
			self:Disable();
			_G[self:GetName().."Text"]:SetFontObject("GameFontDisable");
		end
	end;
	tinsert(widgets, check);
	return check;
end

local enable = MakeCheck("CenturionGamePadEnable", "gamepadEnabled",
	"Enable gamepad", subtitle, -2, -14);
local face = MakeCheck("CenturionGamePadFace", "gamepadFaceMovement",
	"Turn and run toward the stick direction", enable, 0, -4);
local follow = MakeCheck("CenturionGamePadFollow", "gamepadFollowCamera",
	"Character turns with the camera while moving", face, 16, -4);
local invert = MakeCheck("CenturionGamePadInvert", "gamepadInvertY",
	"Invert camera up and down", follow, -16, -4);

local faceNote = panel:CreateFontString(nil, "ARTWORK", "GameFontDisableSmall");
faceNote:SetPoint("LEFT", CenturionGamePadFaceText, "RIGHT", 8, 0);
faceNote:SetText("(off: back-pedal and strafe)");

-- ------------------------------------------------------------ sliders
local function MakeSlider(name, cvar, label, lo, hi, step, fmt, anchor, x, y)
	local slider = CreateFrame("Slider", name, panel, "OptionsSliderTemplate");
	slider:SetWidth(180);
	slider:SetPoint("TOPLEFT", anchor, "BOTTOMLEFT", x, y);
	slider:SetMinMaxValues(lo, hi);
	slider:SetValueStep(step);
	slider.cvar, slider.label, slider.fmt = cvar, label, fmt;
	_G[name.."Low"]:SetText(format(fmt, lo));
	_G[name.."High"]:SetText(format(fmt, hi));
	local function Label(self, value)
		_G[self:GetName().."Text"]:SetText(self.label..": |cffffffff"..format(self.fmt, value).."|r");
	end
	slider:SetScript("OnValueChanged", function(self, value)
		Label(self, value);
		if ( not self.loading ) then
			SetCVar(self.cvar, format("%.2f", value));
		end
	end);
	slider.Load = function(self)
		local value = tonumber(GamePad_Get(self.cvar) or "") or lo;
		self.loading = true;
		self:SetValue(value);
		self.loading = nil;
		Label(self, value);
	end;
	slider.SetUsable = function(self, usable)
		if ( usable ) then
			self:Enable();
			_G[self:GetName().."Text"]:SetFontObject("GameFontNormalSmall");
		else
			self:Disable();
			_G[self:GetName().."Text"]:SetFontObject("GameFontDisableSmall");
		end
	end;
	tinsert(widgets, slider);
	return slider;
end

local controlsHeader = panel:CreateFontString(nil, "ARTWORK", "GameFontNormal");
controlsHeader:SetPoint("TOPLEFT", invert, "BOTTOMLEFT", 2, -14);
controlsHeader:SetText("Sticks");

local camera = MakeSlider("CenturionGamePadCamera", "gamepadCameraSpeed",
	"Camera speed", 0.2, 4, 0.05, "%.2f", controlsHeader, 8, -24);
local turn = MakeSlider("CenturionGamePadTurn", "gamepadTurnSpeed",
	"Turn speed", 2, 40, 1, "%d", camera, 0, -38);
local cursor = MakeSlider("CenturionGamePadCursor", "gamepadCursorSpeed",
	"Cursor speed", 0.2, 4, 0.05, "%.2f", turn, 0, -38);
local leftDead = MakeSlider("CenturionGamePadLeftDead", "gamepadLeftDeadzone",
	"Left stick dead zone", 0.05, 0.6, 0.01, "%.2f", controlsHeader, 228, -24);
local rightDead = MakeSlider("CenturionGamePadRightDead", "gamepadRightDeadzone",
	"Right stick dead zone", 0.05, 0.6, 0.01, "%.2f", leftDead, 0, -38);

-- ------------------------------------------------------------ the layout
local buttonsHeader = panel:CreateFontString(nil, "ARTWORK", "GameFontNormal");
buttonsHeader:SetPoint("TOPLEFT", cursor, "BOTTOMLEFT", -8, -28);
buttonsHeader:SetText("Buttons");

local buttons = panel:CreateFontString(nil, "ARTWORK", "GameFontHighlightSmall");
buttons:SetPoint("TOPLEFT", buttonsHeader, "BOTTOMLEFT", 0, -8);
buttons:SetPoint("RIGHT", panel, "RIGHT", -32, 0);
buttons:SetJustifyH("LEFT");
buttons:SetSpacing(3);
buttons:SetText(
	"|cffffd200A|r Jump    |cffffd200X  B  Y|r Action 1, 2, 3    |cffffd200RB|r Action 4    |cffffd200D-pad|r Action 5 to 8\n"..
	"|cffffd200LB|r Target enemy    |cffffd200L3|r Autorun    |cffffd200R3|r Interact    |cffffd200Start|r Menu    |cffffd200Back|r Cursor mode\n"..
	"|cffffd200Hold LT|r Action 9 to 12 and the bottom-left bar    |cffffd200Hold RT|r the bottom-right bar\n"..
	"In cursor mode the right stick moves the pointer, |cffffd200A|r clicks and |cffffd200B|r right-clicks.");

local note = panel:CreateFontString(nil, "ARTWORK", "GameFontDisableSmall");
note:SetPoint("BOTTOMLEFT", panel, "BOTTOMLEFT", 16, 16);
note:SetPoint("RIGHT", panel, "RIGHT", -32, 0);
note:SetJustifyH("LEFT");

-- ------------------------------------------------------------ state
function panel.Refresh()
	local present = GamePad_Get("gamepadEnabled") ~= nil;
	local on = present and GamePad_Get("gamepadEnabled") ~= "0";
	local faceOn = GamePad_Get("gamepadFaceMovement") ~= "0";
	for _, widget in ipairs(widgets) do
		if ( present ) then
			widget:Load();
		end
		widget:SetUsable(present and (widget == enable or on));
	end
	-- turning with the camera only applies when the stick does not steer
	follow:SetUsable(present and on and not faceOn);
	turn:SetUsable(present and on and faceOn);
	if ( not present ) then
		enable:SetChecked(false);
		note:SetText("Needs the Centurion client tweaks (dinput8.dll), which this client is not running.");
	else
		note:SetText("");
	end
end

panel:SetScript("OnShow", panel.Refresh);

-- No addon name on purpose: from secure FrameXML that files the page with
-- Blizzard's own, under the Game tab, as a child of the Centurion page
-- (CenturionNameTags.lua, earlier in FrameXML.toc).
InterfaceOptions_AddCategory(panel);
