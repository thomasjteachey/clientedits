-- CENTURION: Quick Keybind mode, like the modern client's.
--
-- The Key Bindings window has a "Quick Keybind Mode" button next to Reset to
-- Default (also /quickkeybind and /qkb). In the mode the player points at an action button,
-- a spell in the spellbook or a macro in the macro window and presses a key or
-- mouse button: that key now runs it. Escape over a button clears its keys.
-- Okay (or Escape with nothing under the mouse) saves to the binding set in use,
-- account or character, exactly like the Key Bindings window; Cancel puts every
-- key back.
--
-- How it works: every bindable button gets an OnEnter hook (made the first time
-- the mode starts; the macro window's buttons when it loads). In the mode the
-- hook lays an invisible "binder" button over the one under the mouse. The
-- binder takes the keyboard, the clicks and the wheel, so nothing is cast while
-- binding, and turns what it gets into a key name the way KeyBindingFrame does.
--
-- Other code can stop the mode from starting: put a function in
-- CenturionQuickKeybind_Guards that returns a message while bindings must not be
-- saved (CENTURION_AllStar does, while a borrowed set is on).

CenturionQuickKeybind_Guards = CenturionQuickKeybind_Guards or {};

local active = false;
local hooked = {};      -- button -> true
local gridShown = {};   -- action buttons whose empty slots the mode shows
local overlays = {};    -- action-bar button -> tint texture
local current;          -- the button under the binder
local returnTo;         -- "keybindings" or an Interface Options panel: reopened after

-- ------------------------------------------------------------ what a button binds
-- name prefix, binding command prefix, count, shows empty slots
local BARS = {
	{ "ActionButton",              "ACTIONBUTTON",          12, true },
	{ "BonusActionButton",         "ACTIONBUTTON",          12, false },
	{ "MultiBarBottomLeftButton",  "MULTIACTIONBAR1BUTTON", 12, true },
	{ "MultiBarBottomRightButton", "MULTIACTIONBAR2BUTTON", 12, true },
	{ "MultiBarRightButton",       "MULTIACTIONBAR3BUTTON", 12, true },
	{ "MultiBarLeftButton",        "MULTIACTIONBAR4BUTTON", 12, true },
	{ "ShapeshiftButton",          "SHAPESHIFTBUTTON",      10, false },
	{ "PetActionButton",           "BONUSACTIONBUTTON",     10, false },
};

-- The binding target of a button right now, or nil: { command, label, set }.
-- set(key) binds key to it and returns what SetBinding returned.
local function Target(button)
	if ( button.quickBindCommand ) then
		local command = button.quickBindCommand;
		return command, GetBindingText(command, "BINDING_NAME_"), function(key)
			return SetBinding(key, command);
		end;
	end
	if ( button.quickBindKind == "spell" ) then
		if ( not SpellBookFrame or SpellBookFrame.bookType ~= BOOKTYPE_SPELL ) then
			return nil;
		end
		local id = SpellBook_GetSpellID(button:GetID());
		if ( not id or id > MAX_SPELLS ) then
			return nil;
		end
		local name, rank = GetSpellName(id, BOOKTYPE_SPELL);
		if ( not name or IsPassiveSpell(id, BOOKTYPE_SPELL) ) then
			return nil;
		end
		local spell = name;
		if ( GetCVarBool("ShowAllSpellRanks") and rank and rank ~= "" ) then
			spell = name.."("..rank..")";
		end
		return "SPELL "..spell, spell, function(key)
			return SetBindingSpell(key, spell);
		end;
	end
	if ( button.quickBindKind == "macro" ) then
		if ( not MacroFrame or not button:IsEnabled() or button:IsEnabled() == 0 ) then
			return nil;
		end
		local name = GetMacroInfo(MacroFrame.macroBase + button:GetID());
		if ( not name or name == "" ) then
			return nil;
		end
		return "MACRO "..name, name, function(key)
			return SetBindingMacro(key, name);
		end;
	end
	return nil;
end

-- What a binding command is called, for messages.
local function CommandLabel(command)
	if ( strsub(command, 1, 6) == "SPELL " or strsub(command, 1, 6) == "MACRO " ) then
		return strsub(command, 7);
	end
	return GetBindingText(command, "BINDING_NAME_");
end

local function KeyLabel(key)
	return GetBindingText(key, "KEY_");
end

-- ------------------------------------------------------------ the mode's window
local frame = CreateFrame("Frame", "CenturionQuickKeybindFrame", UIParent);
frame:SetFrameStrata("DIALOG");
frame:SetToplevel(true);
frame:SetSize(440, 132);
frame:SetPoint("TOP", 0, -110);
frame:SetBackdrop({
	bgFile = "Interface\\DialogFrame\\UI-DialogBox-Background",
	edgeFile = "Interface\\DialogFrame\\UI-DialogBox-Border",
	tile = true, tileSize = 32, edgeSize = 32,
	insets = { left = 11, right = 12, top = 12, bottom = 11 },
});
frame:EnableMouse(true);
frame:SetMovable(true);
frame:RegisterForDrag("LeftButton");
frame:SetScript("OnDragStart", frame.StartMoving);
frame:SetScript("OnDragStop", frame.StopMovingOrSizing);
frame:Hide();
tinsert(UISpecialFrames, "CenturionQuickKeybindFrame");

local header = frame:CreateTexture(nil, "ARTWORK");
header:SetTexture("Interface\\DialogFrame\\UI-DialogBox-Header");
header:SetSize(300, 64);
header:SetPoint("TOP", 0, 12);
local title = frame:CreateFontString(nil, "ARTWORK", "GameFontNormal");
title:SetPoint("TOP", header, "TOP", 0, -14);
title:SetText("Quick Keybind Mode");

local help = frame:CreateFontString(nil, "ARTWORK", "GameFontHighlight");
help:SetPoint("TOPLEFT", 22, -28);
help:SetPoint("TOPRIGHT", -22, -28);
help:SetJustifyH("CENTER");
help:SetText("Point at an action button, spell or macro and press a key or mouse button to bind it. Escape clears the button you point at.");

local output = frame:CreateFontString(nil, "ARTWORK", "GameFontNormalSmall");
output:SetPoint("TOP", help, "BOTTOM", 0, -8);
output:SetPoint("LEFT", 22, 0);
output:SetPoint("RIGHT", -22, 0);
output:SetJustifyH("CENTER");

local okay = CreateFrame("Button", "CenturionQuickKeybindFrameOkay", frame, "UIPanelButtonTemplate");
okay:SetSize(110, 22);
okay:SetPoint("BOTTOMRIGHT", frame, "BOTTOM", -4, 18);
okay:SetText(OKAY);

local cancel = CreateFrame("Button", "CenturionQuickKeybindFrameCancel", frame, "UIPanelButtonTemplate");
cancel:SetSize(110, 22);
cancel:SetPoint("BOTTOMLEFT", frame, "BOTTOM", 4, 18);
cancel:SetText(CANCEL);

local function SetOutput(text)
	output:SetText(text or "");
end

local function SetDefaultOutput()
	if ( GetCurrentBindingSet() == 2 ) then  -- CHARACTER_BINDINGS
		SetOutput("|cff808080Saved to this character's key bindings.|r");
	else
		SetOutput("|cff808080Saved to your account's key bindings.|r");
	end
end

-- ------------------------------------------------------------ the binder
local binder = CreateFrame("Button", "CenturionQuickKeybindBinder", UIParent);
binder:SetFrameStrata("FULLSCREEN_DIALOG");
binder:EnableKeyboard(true);
binder:EnableMouseWheel(true);
binder:RegisterForClicks("AnyUp");
binder:Hide();
local glow = binder:CreateTexture(nil, "OVERLAY");
glow:SetAllPoints();
glow:SetTexture("Interface\\Buttons\\ButtonHilight-Square");
glow:SetBlendMode("ADD");

local function ShowTip()
	if ( not current ) then
		return;
	end
	local command, label = Target(current);
	if ( not command ) then
		return;
	end
	GameTooltip:SetOwner(binder, "ANCHOR_RIGHT");
	GameTooltip:SetText(label, 1, 1, 1);
	local keys = { GetBindingKey(command) };
	if ( #keys == 0 ) then
		GameTooltip:AddLine(NOT_BOUND, 0.5, 0.5, 0.5);
	else
		for i, key in ipairs(keys) do
			keys[i] = KeyLabel(key);
		end
		GameTooltip:AddLine(table.concat(keys, ", "), NORMAL_FONT_COLOR.r, NORMAL_FONT_COLOR.g, NORMAL_FONT_COLOR.b);
	end
	GameTooltip:AddLine("Press a key to bind it. Escape clears it.", 0.5, 0.5, 0.5, 1);
	GameTooltip:Show();
end

local function Unpoint()
	current = nil;
	binder:Hide();
	binder:ClearAllPoints();
	if ( GameTooltip:IsOwned(binder) ) then
		GameTooltip:Hide();
	end
end

-- KeyBindingFrame_OnKeyDown's key names. nil = not something to bind.
local MOUSE = { LeftButton = "BUTTON1", RightButton = "BUTTON2", MiddleButton = "BUTTON3" };
local MODIFIERS = { LSHIFT = 1, RSHIFT = 1, LCTRL = 1, RCTRL = 1, LALT = 1, RALT = 1, UNKNOWN = 1 };

local function KeyName(keyOrButton)
	local key = MOUSE[keyOrButton] or keyOrButton;
	local n = strmatch(key, "^Button(%d+)$");
	if ( n ) then
		key = "BUTTON"..n;
	end
	if ( MODIFIERS[key] ) then
		return nil;
	end
	local plain = not IsShiftKeyDown() and not IsControlKeyDown() and not IsAltKeyDown();
	if ( (key == "BUTTON1" or key == "BUTTON2") and plain ) then
		return nil;  -- a plain left or right click stays a click
	end
	if ( IsShiftKeyDown() ) then
		key = "SHIFT-"..key;
	end
	if ( IsControlKeyDown() ) then
		key = "CTRL-"..key;
	end
	if ( IsAltKeyDown() ) then
		key = "ALT-"..key;
	end
	return key, plain;
end

local function Bind(keyOrButton)
	if ( not current ) then
		return;
	end
	if ( GetBindingFromClick(keyOrButton) == "SCREENSHOT" ) then
		RunBinding("SCREENSHOT");
		return;
	end
	local command, label, set = Target(current);
	if ( not command ) then
		return;
	end
	local key, plain = KeyName(keyOrButton);
	if ( not key ) then
		return;
	end
	local old = { GetBindingKey(command) };

	if ( key == "ESCAPE" and plain ) then
		for _, k in ipairs(old) do
			SetBinding(k);
		end
		if ( #old > 0 ) then
			SetOutput(format("|cffffd100%s|r is unbound.", label));
		end
		ShowTip();
		return;
	end
	if ( old[1] == key ) then
		ShowTip();
		return;
	end

	-- The new key comes first, the old first key stays as the second.
	local was = GetBindingAction(key);
	for _, k in ipairs(old) do
		SetBinding(k);
	end
	if ( not set(key) ) then
		for _, k in ipairs(old) do
			set(k);
		end
		SetOutput("|cffff2020"..KEYBINDINGFRAME_MOUSEWHEEL_ERROR.."|r");
		ShowTip();
		return;
	end
	if ( old[1] and old[1] ~= key ) then
		set(old[1]);
	end

	if ( was and was ~= "" and was ~= command ) then
		SetOutput(format("|cffffd100%s|r now runs |cffffd100%s|r (it ran %s).", KeyLabel(key), label, CommandLabel(was)));
	else
		SetOutput(format("|cffffd100%s|r now runs |cffffd100%s|r.", KeyLabel(key), label));
	end
	ShowTip();
end

binder:SetScript("OnKeyDown", function(self, key) Bind(key); end);
binder:SetScript("OnClick", function(self, button) Bind(button); end);
binder:SetScript("OnMouseWheel", function(self, delta)
	Bind(delta > 0 and "MOUSEWHEELUP" or "MOUSEWHEELDOWN");
end);
binder:SetScript("OnLeave", Unpoint);

local function Point(button)
	if ( not active or not button:IsVisible() or not Target(button) ) then
		return;
	end
	current = button;
	binder:ClearAllPoints();
	binder:SetAllPoints(button);
	binder:Show();
	ShowTip();
end

-- ------------------------------------------------------------ hooks
local function Hook(button, command, kind)
	if ( not button or hooked[button] ) then
		return;
	end
	hooked[button] = true;
	button.quickBindCommand = command;
	button.quickBindKind = kind;
	button:HookScript("OnEnter", Point);
end

local function HookMacroButtons()
	for i = 1, max(MAX_ACCOUNT_MACROS or 0, MAX_CHARACTER_MACROS or 0) do
		Hook(_G["MacroButton"..i], nil, "macro");
	end
end

local function HookAll()
	for _, bar in ipairs(BARS) do
		for i = 1, bar[3] do
			Hook(_G[bar[1]..i], bar[2]..i);
		end
	end
	for i = 1, SPELLS_PER_PAGE or 12 do
		Hook(_G["SpellButton"..i], nil, "spell");
	end
	HookMacroButtons();
end

-- ------------------------------------------------------------ start / stop
local function ShowBars(on)
	for _, bar in ipairs(BARS) do
		for i = 1, bar[3] do
			local button = _G[bar[1]..i];
			if ( button ) then
				local tint = overlays[button];
				if ( on and not tint ) then
					tint = button:CreateTexture(nil, "OVERLAY");
					tint:SetAllPoints();
					tint:SetTexture("Interface\\Buttons\\ButtonHilight-Square");
					tint:SetBlendMode("ADD");
					tint:SetVertexColor(0.25, 0.55, 1.0, 0.55);
					overlays[button] = tint;
				end
				if ( tint ) then
					if ( on ) then tint:Show(); else tint:Hide(); end
				end
				if ( bar[4] ) then
					if ( on and not gridShown[button] ) then
						gridShown[button] = true;
						ActionButton_ShowGrid(button);
					elseif ( not on and gridShown[button] ) then
						gridShown[button] = nil;
						ActionButton_HideGrid(button);
					end
				end
			end
		end
	end
end

function CenturionQuickKeybind_Stop(save)
	if ( not active ) then
		return;
	end
	active = false;
	Unpoint();
	if ( save ) then
		SaveBindings(GetCurrentBindingSet());
	else
		LoadBindings(GetCurrentBindingSet());
	end
	ShowBars(false);
	frame:Hide();
	local back = returnTo;
	returnTo = nil;
	if ( back == "keybindings" ) then
		if ( KeyBindingFrame ) then
			ShowUIPanel(KeyBindingFrame);
		end
	elseif ( back ) then
		InterfaceOptionsFrame_OpenToCategory(back);
	end
end

function CenturionQuickKeybind_Start()
	if ( active ) then
		return;
	end
	if ( InCombatLockdown() ) then
		UIErrorsFrame:AddMessage(ERR_NOT_IN_COMBAT, 1.0, 0.1, 0.1, 1.0);
		return;
	end
	for _, guard in ipairs(CenturionQuickKeybind_Guards) do
		local ok, message = pcall(guard);
		if ( ok and message ) then
			UIErrorsFrame:AddMessage(message, 1.0, 0.1, 0.1, 1.0);
			return;
		end
	end
	if ( KeyBindingFrame and KeyBindingFrame:IsShown() ) then
		-- Its unsaved changes stay loaded: the mode's Okay saves them with the
		-- rest, its Cancel drops them. Hiding it brings the game menu back,
		-- which is put away just below.
		returnTo = "keybindings";
		KeyBindingFrame_SetSelected(nil);
		HideUIPanel(KeyBindingFrame);
	elseif ( InterfaceOptionsFrame and InterfaceOptionsFrame:IsShown() ) then
		-- Like its Okay button, without bringing the game menu back.
		returnTo = InterfaceOptionsFramePanelContainer and InterfaceOptionsFramePanelContainer.displayedPanel;
		InterfaceOptionsFrame.lastFrame = nil;
		InterfaceOptionsFrameOkay_OnClick(InterfaceOptionsFrameOkay, "LeftButton", true);
		InterfaceOptionsFrame:Hide();
	end
	if ( GameMenuFrame and GameMenuFrame:IsShown() ) then
		HideUIPanel(GameMenuFrame);
	end
	HookAll();
	active = true;
	ShowBars(true);
	SetDefaultOutput();
	frame:Show();
end

okay:SetScript("OnClick", function()
	PlaySound("gsTitleOptionOK");
	CenturionQuickKeybind_Stop(true);
end);
cancel:SetScript("OnClick", function()
	PlaySound("gsTitleOptionExit");
	CenturionQuickKeybind_Stop(false);
end);
-- Escape (UISpecialFrames) or anything else that hides the window keeps the keys.
frame:SetScript("OnHide", function()
	CenturionQuickKeybind_Stop(true);
end);

frame:RegisterEvent("PLAYER_REGEN_DISABLED");
frame:RegisterEvent("ADDON_LOADED");
frame:SetScript("OnEvent", function(self, event, name)
	if ( event == "PLAYER_REGEN_DISABLED" ) then
		-- Fires just before combat lockdown: keep what was bound and get out.
		if ( active ) then
			CenturionQuickKeybind_Stop(true);
			DEFAULT_CHAT_FRAME:AddMessage("Quick Keybind Mode ended: you entered combat. Your keys were kept.", 1.0, 0.82, 0.0);
		end
	elseif ( event == "ADDON_LOADED" and name == "Blizzard_MacroUI" ) then
		if ( next(hooked) ) then
			HookMacroButtons();
		end
	elseif ( event == "ADDON_LOADED" and name == "Blizzard_BindingUI" ) then
		CenturionQuickKeybind_AddButton();
	end
end);

-- ------------------------------------------------------------ entry points
SLASH_CENTURIONQUICKKEYBIND1 = "/quickkeybind";
SLASH_CENTURIONQUICKKEYBIND2 = "/qkb";
SlashCmdList["CENTURIONQUICKKEYBIND"] = function()
	CenturionQuickKeybind_Start();
end;

-- The button in the Key Bindings window (Blizzard_BindingUI loads on demand).
-- It goes in the bottom row after Reset to Default, as in the modern client;
-- to make room Reset to Default is 116 wide and Unbind Key, Okay and Cancel
-- 108 (all 130 in stock; Okay and Unbind Key hang off Cancel's left, so they
-- follow). Preview: staged-centurion-ui/render/keybinding_render.py, option B.
function CenturionQuickKeybind_AddButton()
	if ( not KeyBindingFrame or KeyBindingFrameQuickKeybindButton ) then
		return;
	end
	KeyBindingFrameDefaultButton:SetWidth(116);
	KeyBindingFrameUnbindButton:SetWidth(108);
	KeyBindingFrameOkayButton:SetWidth(108);
	KeyBindingFrameCancelButton:SetWidth(108);

	local button = CreateFrame("Button", "KeyBindingFrameQuickKeybindButton", KeyBindingFrame, "UIPanelButtonTemplate");
	button:SetSize(128, 22);
	button:SetPoint("LEFT", KeyBindingFrameDefaultButton, "RIGHT", 0, 0);
	button:SetText("Quick Keybind Mode");
	button:SetScript("OnClick", function()
		PlaySound("igMainMenuOptionCheckBoxOn");
		CenturionQuickKeybind_Start();
	end);
	button:SetScript("OnEnter", function(self)
		GameTooltip:SetOwner(self, "ANCHOR_TOP");
		GameTooltip:SetText("Quick Keybind Mode", 1, 1, 1);
		GameTooltip:AddLine("Point at an action button, spell or macro and press a key to bind it.", nil, nil, nil, 1);
		GameTooltip:Show();
	end);
	button:SetScript("OnLeave", GameTooltip_Hide);
end
CenturionQuickKeybind_AddButton();
