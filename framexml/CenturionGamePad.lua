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
subtitle:SetHeight(24);
subtitle:SetJustifyH("LEFT");
subtitle:SetJustifyV("TOP");
subtitle:SetText("Xbox controllers; PlayStation ones through Steam Input or DS4Windows. Changes apply at once.");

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

-- the stock Interface Options panel is 413 x 429: every row here counts
local enable = MakeCheck("CenturionGamePadEnable", "gamepadEnabled",
	"Enable gamepad", subtitle, -2, -8);
local face = MakeCheck("CenturionGamePadFace", "gamepadFaceMovement",
	"Turn and run toward the stick", enable, 0, -2);
local follow = MakeCheck("CenturionGamePadFollow", "gamepadFollowCamera",
	"Otherwise: turn with the camera while moving", face, 16, -2);
local invert = MakeCheck("CenturionGamePadInvert", "gamepadInvertY",
	"Invert camera up and down", follow, -16, -2);
local showHUD = MakeCheck("CenturionGamePadShowHUD", "gamepadHUD",
	"Show the controller action bars", invert, 0, -2);

-- ------------------------------------------------------------ sliders
local function MakeSlider(name, cvar, label, lo, hi, step, fmt, anchor, x, y)
	local slider = CreateFrame("Slider", name, panel, "OptionsSliderTemplate");
	slider:SetWidth(165);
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
controlsHeader:SetPoint("TOPLEFT", showHUD, "BOTTOMLEFT", 2, -10);
controlsHeader:SetText("Sticks");

local camera = MakeSlider("CenturionGamePadCamera", "gamepadCameraSpeed",
	"Camera speed", 0.2, 4, 0.05, "%.2f", controlsHeader, 8, -24);
local turn = MakeSlider("CenturionGamePadTurn", "gamepadTurnSpeed",
	"Turn speed", 2, 40, 1, "%d", camera, 0, -38);
local cursor = MakeSlider("CenturionGamePadCursor", "gamepadCursorSpeed",
	"Cursor speed", 0.2, 4, 0.05, "%.2f", turn, 0, -38);
local leftDead = MakeSlider("CenturionGamePadLeftDead", "gamepadLeftDeadzone",
	"Left stick dead zone", 0.05, 0.6, 0.01, "%.2f", controlsHeader, 196, -24);
local rightDead = MakeSlider("CenturionGamePadRightDead", "gamepadRightDeadzone",
	"Right stick dead zone", 0.05, 0.6, 0.01, "%.2f", leftDead, 0, -38);
local hudScale = MakeSlider("CenturionGamePadHUDScale", "gamepadHUDScale",
	"Action bar size", 0.5, 1.5, 0.05, "%.2f", rightDead, 0, -38);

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
	hudScale:SetUsable(present and on and GamePad_Get("gamepadHUD") ~= "0");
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

-- ====================================================================
-- Gamepad Buttons: what each controller button does, with LT / RT held.
--
-- The DLL keeps the whole mapping in one CVar, gamepadBindings:
-- "A=JUMP;B=ACTIONBUTTON2;...;LT+A=...;" (every slot, empty = nothing).
-- This page rewrites the string; "RESET" puts the defaults back. Commands
-- are the game's own key binding names, plus the controller's CURSOR,
-- CLICK and RIGHTCLICK.
-- ====================================================================

-- two columns of seven (the panel is 413 wide)
local BUTTONS = {
	{ "A", "A" }, { "B", "B" }, { "X", "X" }, { "Y", "Y" },
	{ "LB", "LB" }, { "RB", "RB" }, { "START", "Start" },
	{ "DPADUP", "D-up" }, { "DPADDOWN", "D-down" },
	{ "DPADLEFT", "D-left" }, { "DPADRIGHT", "D-right" },
	{ "LS", "L3" }, { "RS", "R3" }, { "BACK", "Back" },
};
local LAYERS = { { "", "Press" }, { "LT+", "Hold LT" }, { "RT+", "Hold RT" }, { "LT+RT+", "Hold LT + RT" } };
local ALL_PREFIXES = { "", "LT+", "RT+", "LT+RT+" };
local PAD_COMMANDS = {
	{ "CURSOR", "Cursor mode (on / off)" },
	{ "CLICK", "Left mouse button" },
	{ "RIGHTCLICK", "Right mouse button" },
};

local bpanel = CreateFrame("Frame", "CenturionGamePadButtonsPanel", UIParent);
bpanel.name = "Gamepad Buttons";
bpanel.parent = "Centurion";
bpanel:Hide();

local btitle = bpanel:CreateFontString(nil, "ARTWORK", "GameFontNormalLarge");
btitle:SetPoint("TOPLEFT", 16, -16);
btitle:SetText("Gamepad Buttons");

local bsubtitle = bpanel:CreateFontString(nil, "ARTWORK", "GameFontHighlightSmall");
bsubtitle:SetPoint("TOPLEFT", btitle, "BOTTOMLEFT", 0, -8);
bsubtitle:SetPoint("RIGHT", bpanel, "RIGHT", -32, 0);
bsubtitle:SetHeight(24);
bsubtitle:SetJustifyH("LEFT");
bsubtitle:SetJustifyV("TOP");
bsubtitle:SetText("Click a slot to choose what that button does. Each tab is a layer: the button alone, or with LT, RT or both held.");

local map = {};
local mapString = nil;

local function ParseMap()
	mapString = GamePad_Get("gamepadBindings");
	wipe(map);
	if ( not mapString ) then
		return false;
	end
	for key, command in gmatch(mapString, "([^;=]+)=([^;]*);") do
		map[key] = command;
	end
	return true;
end

local function SaveMap()
	local parts = {};
	for _, prefix in ipairs(ALL_PREFIXES) do
		for _, button in ipairs(BUTTONS) do
			local key = prefix..button[1];
			tinsert(parts, key.."="..(map[key] or "")..";");
		end
	end
	mapString = table.concat(parts);
	SetCVar("gamepadBindings", mapString);
end

local function CommandName(command)
	if ( not command or command == "" ) then
		return "|cff808080None|r";
	end
	for _, pad in ipairs(PAD_COMMANDS) do
		if ( pad[1] == command ) then
			return pad[2];
		end
	end
	-- the action-bar buttons in short, so they fit the slot
	local bar, index = string.match(command, "^(.-BUTTON)(%d+)$");
	local SHORT = {
		ACTIONBUTTON = "Action bar ", MULTIACTIONBAR1BUTTON = "Bottom left bar ",
		MULTIACTIONBAR2BUTTON = "Bottom right bar ", MULTIACTIONBAR3BUTTON = "Right bar ",
		MULTIACTIONBAR4BUTTON = "Right bar 2, ",
	};
	if ( bar and SHORT[bar] ) then
		return SHORT[bar]..index;
	end
	return GetBindingText(command, "BINDING_NAME_");
end

-- the game's key bindings, grouped under the Key Bindings screen's headers;
-- long groups are split so no menu runs off the screen
local categories;
local function BuildCategories()
	categories = {};
	local current;
	for i = 1, GetNumBindings() do
		local command = GetBinding(i);
		if ( command and strsub(command, 1, 7) == "HEADER_" ) then
			local title = _G["BINDING_"..command];
			if ( title and title ~= "" ) then
				current = { title = title, list = {} };
				tinsert(categories, current);
			end
		elseif ( command and current ) then
			tinsert(current.list, { command, GetBindingText(command, "BINDING_NAME_") });
		end
	end
	local split = {};
	for _, category in ipairs(categories) do
		local count = #category.list;
		if ( count > 0 and count <= 25 ) then
			tinsert(split, category);
		elseif ( count > 25 ) then
			for part = 1, ceil(count / 25) do
				local chunk = { title = category.title.." ("..part..")", list = {} };
				for n = (part - 1) * 25 + 1, min(part * 25, count) do
					tinsert(chunk.list, category.list[n]);
				end
				tinsert(split, chunk);
			end
		end
	end
	categories = split;
end

local slots = {};
local menuKey;
local menu = CreateFrame("Frame", "CenturionGamePadBindMenu", bpanel, "UIDropDownMenuTemplate");

local function Choose(self, command)
	if ( menuKey ) then
		map[menuKey] = command;
		SaveMap();
	end
	CloseDropDownMenus();
	bpanel.Refresh();
end

local function MenuInit(self, level)
	local info;
	if ( level == 1 ) then
		info = UIDropDownMenu_CreateInfo();
		info.text = menuKey and ("|cffffd200"..menuKey.."|r") or "";
		info.isTitle = true;
		info.notCheckable = true;
		UIDropDownMenu_AddButton(info, 1);

		info = UIDropDownMenu_CreateInfo();
		info.text = "None";
		info.func = Choose;
		info.arg1 = "";
		info.checked = (map[menuKey] or "") == "";
		UIDropDownMenu_AddButton(info, 1);

		info = UIDropDownMenu_CreateInfo();
		info.text = "Controller";
		info.hasArrow = true;
		info.value = "PAD";
		info.notCheckable = true;
		UIDropDownMenu_AddButton(info, 1);

		for index, category in ipairs(categories) do
			info = UIDropDownMenu_CreateInfo();
			info.text = category.title;
			info.hasArrow = true;
			info.value = index;
			info.notCheckable = true;
			UIDropDownMenu_AddButton(info, 1);
		end
	elseif ( level == 2 ) then
		local value = UIDROPDOWNMENU_MENU_VALUE;
		local list = (value == "PAD") and PAD_COMMANDS or (categories[value] and categories[value].list) or {};
		for _, entry in ipairs(list) do
			info = UIDropDownMenu_CreateInfo();
			info.text = entry[2];
			info.func = Choose;
			info.arg1 = entry[1];
			info.checked = (map[menuKey] == entry[1]);
			UIDropDownMenu_AddButton(info, 2);
		end
	end
end

local function OpenMenu(slot)
	if ( not categories ) then
		BuildCategories();
	end
	menuKey = slot.key;
	UIDropDownMenu_Initialize(menu, MenuInit, "MENU");
	ToggleDropDownMenu(1, nil, menu, slot, 0, 0);
	PlaySound("igMainMenuOptionCheckBoxOn");
end

-- the tabs: one layer at a time
local layer = 1;
bpanel.numTabs = #LAYERS;
for index, entry in ipairs(LAYERS) do
	local tab = CreateFrame("Button", "CenturionGamePadButtonsPanelTab"..index, bpanel, "OptionsFrameTabButtonTemplate");
	tab:SetID(index);
	tab:SetText(entry[2]);
	if ( index == 1 ) then
		tab:SetPoint("TOPLEFT", bsubtitle, "BOTTOMLEFT", 0, -6);
	else
		tab:SetPoint("LEFT", "CenturionGamePadButtonsPanelTab"..(index - 1), "RIGHT", -16, 0);
	end
	PanelTemplates_TabResize(tab, 0);
	tab:SetScript("OnClick", function(self)
		layer = self:GetID();
		PanelTemplates_SetTab(bpanel, layer);
		CloseDropDownMenus();
		PlaySound("igCharacterInfoTab");
		bpanel.Refresh();
	end);
end
PanelTemplates_SetTab(bpanel, 1);

local tabLine = bpanel:CreateTexture(nil, "ARTWORK");
tabLine:SetTexture(1, 1, 1, 0.2);
tabLine:SetHeight(1);
tabLine:SetPoint("TOPLEFT", "CenturionGamePadButtonsPanelTab1", "BOTTOMLEFT", 0, 1);
tabLine:SetPoint("RIGHT", bpanel, "RIGHT", -16, 0);

-- the grid: one slot per button, for the layer on the open tab
for index, button in ipairs(BUTTONS) do
	local column, row = floor((index - 1) / 7), (index - 1) % 7;
	local label = bpanel:CreateFontString(nil, "ARTWORK", "GameFontNormalSmall");
	label:SetPoint("TOPLEFT", "CenturionGamePadButtonsPanelTab1", "BOTTOMLEFT", 2 + column * 192, -18 - row * 27);
	label:SetWidth(52);
	label:SetJustifyH("LEFT");
	label:SetText(button[2]);
	local slot = CreateFrame("Button", "CenturionGamePadSlot"..index, bpanel, "UIPanelButtonTemplate");
	slot:SetWidth(126);
	slot:SetHeight(22);
	slot:SetPoint("LEFT", label, "LEFT", 54, 0);
	slot.button = button[1];
	local text = slot:GetFontString();
	text:SetFontObject("GameFontHighlightSmall");
	text:SetWidth(116);
	text:SetHeight(12);
	slot:SetScript("OnClick", OpenMenu);
	tinsert(slots, slot);
end

local cursorHint = bpanel:CreateFontString(nil, "ARTWORK", "GameFontHighlightSmall");
cursorHint:SetPoint("TOPLEFT", "CenturionGamePadButtonsPanelTab1", "BOTTOMLEFT", 2, -18 - 7 * 27 - 4);
cursorHint:SetPoint("RIGHT", bpanel, "RIGHT", -24, 0);
cursorHint:SetHeight(24);
cursorHint:SetJustifyH("LEFT");
cursorHint:SetJustifyV("TOP");
cursorHint:SetText("In cursor mode (|cffffd200Back|r) the right stick moves the pointer, |cffffd200A|r clicks and |cffffd200B|r right-clicks.");

local reset = CreateFrame("Button", "CenturionGamePadResetButtons", bpanel, "UIPanelButtonTemplate");
reset:SetWidth(150);
reset:SetHeight(22);
reset:SetPoint("BOTTOMLEFT", bpanel, "BOTTOMLEFT", 16, 16);
reset:SetText("Reset to defaults");
reset:SetScript("OnClick", function()
	SetCVar("gamepadBindings", "RESET");
	mapString = "RESET";
	PlaySound("igMainMenuOptionCheckBoxOn");
end);

local bnote = bpanel:CreateFontString(nil, "ARTWORK", "GameFontDisableSmall");
bnote:SetPoint("LEFT", reset, "RIGHT", 12, 0);
bnote:SetPoint("RIGHT", bpanel, "RIGHT", -32, 0);
bnote:SetJustifyH("LEFT");

function bpanel.Refresh()
	local present = ParseMap();
	for _, slot in ipairs(slots) do
		slot.key = LAYERS[layer][1]..slot.button;
		slot:SetText(CommandName(map[slot.key]));
		if ( present ) then
			slot:Enable();
		else
			slot:Disable();
		end
	end
	if ( present ) then
		reset:Enable();
		bnote:SetText("Changes apply at once.");
	else
		reset:Disable();
		bnote:SetText("Needs the Centurion client tweaks (dinput8.dll), which this client is not running.");
	end
end

-- the DLL answers a reset by writing the defaults back a moment later
local elapsed = 0;
bpanel:SetScript("OnUpdate", function(self, delta)
	elapsed = elapsed + delta;
	if ( elapsed < 0.3 ) then
		return;
	end
	elapsed = 0;
	if ( GamePad_Get("gamepadBindings") ~= mapString ) then
		self.Refresh();
	end
end);
bpanel:SetScript("OnShow", bpanel.Refresh);

InterfaceOptions_AddCategory(bpanel);
