-- CENTURION: Edit Mode, in the style of the modern client's HUD Edit Mode.
--
-- Escape menu > Edit Mode (or /editmode; /em is the emote command). A grid appears, every HUD frame gets
-- a blue box with its name: drag a box to move the frame (it snaps to the grid
-- and to the other frames), click it to open its settings (size, and for the
-- action bars orientation, rows, icons, padding and when the bar shows).
-- Layouts are saved account-wide in CENTURION_EDIT_MODE (RegisterForSave);
-- each character remembers which layout it uses. Two preset layouts come
-- built in and cannot be changed (saving one asks for a new name): "Classic"
-- is the stock 3.3.5 layout, "Modern" is WoW Forever's Modern preset.
--
-- How frames are moved without fighting the stock UI:
--   * Action buttons are never reparented (multi-bar buttons take their page
--     from their parent). Each bar gets an invisible holder that is a sibling
--     of its buttons, and the buttons are anchored to the holder.
--   * The cast bar and chat frame are taken out of UIParent's frame position
--     manager with ignoreFramePositionManager, as stock code allows.
--   * Frames that stock code re-anchors (player frame vehicle slide, buffs
--     under a GM ticket, quest tracker, chat) get a SetPoint hook that puts
--     them back.
-- Protected frames cannot move in combat: Edit Mode closes when combat starts,
-- and any re-placement that combat blocked runs when it ends.
--
-- Addons can add their own frames with CenturionEditMode_RegisterSystem
-- (see the bottom of this file).

local CLASSIC = "Classic";
local MODERN = "Modern";

-- Preset layouts, in menu order. Modern is WoW Forever's Modern preset
-- (Blizzard_EditMode Mainline\EditModePresetLayouts.lua, loaded by Forever's
-- "camelot" game type): its bars, micro menu, bags, buffs, minimap and
-- tracker sit where Classic has them, which is where 3.3.5 has them too.
-- What Modern changes: player, target and focus frames go to the bottom
-- centre, and the chat frame is 430x170 instead of 430x120.
local PRESETS = {
	[CLASSIC] = {},
	[MODERN] = {
		PlayerFrame = { point = "BOTTOMRIGHT", relativePoint = "BOTTOM", x = -300, y = 250 },
		TargetFrame = { point = "BOTTOMLEFT", relativePoint = "BOTTOM", x = 300, y = 250 },
		FocusFrame = { point = "BOTTOMLEFT", relativePoint = "BOTTOM", x = 520, y = 265 },
		Chat = { width = 430, height = 170 },
	},
};
local PRESET_ORDER = { CLASSIC, MODERN };

local SNAP_DISTANCE = 8;
local DRAG_THRESHOLD = 4;

RegisterForSave("CENTURION_EDIT_MODE");

local systems = {};      -- key -> system
local systemList = {};   -- in registration order
local db;                -- CENTURION_EDIT_MODE, once variables are loaded
local working = {};      -- layout being shown (and edited), key -> data
local editing = false;
local dirty = false;
local pendingApply = false;
local selected;
local placing = false;   -- our own SetPoint calls, ignored by the hooks

local Manager, Settings, Grid, OverlayParent;

-- ====================================================================
-- helpers
-- ====================================================================

local function CopyTable(source)
	local copy = {};
	for key, value in pairs(source) do
		if ( type(value) == "table" ) then
			copy[key] = CopyTable(value);
		else
			copy[key] = value;
		end
	end
	return copy;
end

local function CharacterKey()
	return (GetRealmName() or "?").."-"..(UnitName("player") or "?");
end

local function Print(text)
	DEFAULT_CHAT_FRAME:AddMessage("|cff3fbfffEdit Mode:|r "..text);
end

-- how much bigger a frame draws than UIParent does
local function RelativeScale(frame)
	return frame:GetEffectiveScale() / UIParent:GetEffectiveScale();
end

-- left, bottom, width, height in UIParent units
local function RectOf(frame)
	local left, bottom, width, height = frame:GetRect();
	if ( not left ) then
		return nil;
	end
	local scale = RelativeScale(frame);
	return left * scale, bottom * scale, width * scale, height * scale;
end

-- the anchor a frame keeps when the screen size changes: the nearest edge or
-- the centre on each axis, like the modern client does
local function AnchorFromRect(left, bottom, width, height)
	local screenWidth, screenHeight = UIParent:GetWidth(), UIParent:GetHeight();
	local centerX, centerY = left + width / 2, bottom + height / 2;
	local horizontal, x, vertical, y;
	if ( centerX < screenWidth / 3 ) then
		horizontal, x = "LEFT", left;
	elseif ( centerX > screenWidth * 2 / 3 ) then
		horizontal, x = "RIGHT", left + width - screenWidth;
	else
		horizontal, x = "", centerX - screenWidth / 2;
	end
	if ( centerY < screenHeight / 3 ) then
		vertical, y = "BOTTOM", bottom;
	elseif ( centerY > screenHeight * 2 / 3 ) then
		vertical, y = "TOP", bottom + height - screenHeight;
	else
		vertical, y = "", centerY - screenHeight / 2;
	end
	local point = vertical..horizontal;
	if ( point == "" ) then
		point = "CENTER";
	end
	return point, floor(x * 10 + 0.5) / 10, floor(y * 10 + 0.5) / 10;
end

-- relativePoint is only set by presets (Forever anchors the player frame's
-- BOTTOMRIGHT to the screen's BOTTOM); a dragged frame anchors point to point
local function PlaceFrame(frame, point, x, y, relativePoint)
	local scale = RelativeScale(frame);
	placing = true;
	frame:ClearAllPoints();
	frame:SetPoint(point, UIParent, relativePoint or point, x / scale, y / scale);
	placing = false;
end

local function SetAnchor(data, point, x, y)
	data.point, data.x, data.y = point, x, y;
	data.relativePoint = nil;
end

local function SavePoints(frame)
	local points = {};
	for i = 1, frame:GetNumPoints() do
		points[i] = { frame:GetPoint(i) };
	end
	return points;
end

local function RestorePoints(frame, points)
	placing = true;
	frame:ClearAllPoints();
	for _, point in ipairs(points) do
		frame:SetPoint(unpack(point));
	end
	placing = false;
end

local function Blocked(sys)
	return InCombatLockdown() and sys.protected;
end

-- ====================================================================
-- systems
-- ====================================================================
-- A system is one movable thing. Fields:
--   key, name           saved key and the label on its box
--   frame               the frame that is positioned (and scaled)
--   regionTL, regionBR  frames whose corners bound the box (default frame)
--   scaleFrames         frames that get the size setting (default frame)
--   protected           cannot be touched in combat
--   managed             taken out of UIParent's frame position manager when moved
--   reassert            re-place it whenever stock code calls SetPoint on it
--   settings            extra settings (see Settings below)
--   Available(sys)      false hides the box (e.g. micro menu in Classic style)
--   Layout(sys, data)   lays out children; Unlayout(sys) puts them back
--   Restore(sys)        extra work when going back to stock
--   OnApply(sys, data)  extra work after it is placed

local function Data(sys)
	return working[sys.key];
end

local function DataFor(sys)
	local data = working[sys.key];
	if ( not data ) then
		data = {};
		working[sys.key] = data;
	end
	return data;
end

local function Setting(sys, key, default)
	local data = working[sys.key];
	if ( data and data[key] ~= nil ) then
		return data[key];
	end
	if ( type(default) == "function" ) then
		return default(sys);
	end
	return default;
end

local function IsAvailable(sys)
	return not sys.Available or sys:Available();
end

local function ApplyScale(sys, data)
	local scale = data and data.scale or 1;
	for _, frame in ipairs(sys.scaleFrames) do
		frame:SetScale(sys.baseScales[frame] * scale);
	end
end

-- the data a system is drawn with, or nil for the stock look
local function ActiveData(sys)
	local data = Data(sys);
	if ( not data or not next(data) or not IsAvailable(sys) ) then
		return nil;
	end
	return data;
end

-- where an unmoved frame goes
local function Home(sys)
	if ( sys.Home ) then
		sys:Home();
	else
		RestorePoints(sys.frame, sys.stockPoints);
	end
end

local function RestoreSystem(sys)
	if ( not sys.touched ) then
		return;
	end
	if ( Blocked(sys) ) then
		pendingApply = true;
		return;
	end
	if ( sys.Unlayout ) then
		sys:Unlayout();
	end
	ApplyScale(sys, nil);
	if ( sys.managed ) then
		sys.frame.ignoreFramePositionManager = nil;
	end
	RestorePoints(sys.frame, sys.stockPoints);
	if ( sys.Restore ) then
		sys:Restore();
	end
	sys.touched = nil;
end

local function PlaceSystem(sys, data)
	if ( Blocked(sys) ) then
		pendingApply = true;
		return;
	end
	sys.touched = true;
	ApplyScale(sys, data);
	if ( sys.Layout ) then
		sys:Layout(data);
	end
	if ( data.point ) then
		if ( sys.managed ) then
			sys.frame.ignoreFramePositionManager = true;
		end
		PlaceFrame(sys.frame, data.point, data.x, data.y, data.relativePoint);
	else
		if ( sys.managed ) then
			sys.frame.ignoreFramePositionManager = nil;
		end
		Home(sys);
	end
	if ( sys.OnApply ) then
		sys:OnApply(data);
	end
end

local function ApplySystem(sys)
	local data = ActiveData(sys);
	if ( data ) then
		PlaceSystem(sys, data);
	else
		RestoreSystem(sys);
	end
end

-- restore first, then place: two systems can share a frame (the art bar is
-- "Action Bar 1" in Classic style and "Experience Bar" in Modern style)
local function ApplyAll()
	pendingApply = false;
	for _, sys in ipairs(systemList) do
		if ( not ActiveData(sys) ) then
			RestoreSystem(sys);
		end
	end
	for _, sys in ipairs(systemList) do
		local data = ActiveData(sys);
		if ( data ) then
			PlaceSystem(sys, data);
		end
	end
	if ( not InCombatLockdown() ) then
		UIParent_ManageFramePositions();
	end
end

-- stock code moved a frame we placed: put it back
local function Reassert(sys)
	if ( placing or not sys.touched ) then
		return;
	end
	local data = Data(sys);
	if ( not data or not data.point ) then
		return;
	end
	if ( Blocked(sys) ) then
		pendingApply = true;
		return;
	end
	PlaceFrame(sys.frame, data.point, data.x, data.y, data.relativePoint);
	if ( sys.OnApply ) then
		sys:OnApply(data);
	end
end

local function RegisterSystem(sys)
	assert(sys.key and sys.frame, "Edit Mode system needs a key and a frame");
	if ( systems[sys.key] ) then
		return systems[sys.key];
	end
	sys.name = sys.name or sys.key;
	sys.regionTL = sys.regionTL or sys.frame;
	sys.regionBR = sys.regionBR or sys.regionTL;
	sys.scaleFrames = sys.scaleFrames or { sys.frame };
	sys.baseScales = {};
	for _, frame in ipairs(sys.scaleFrames) do
		sys.baseScales[frame] = frame:GetScale();
	end
	sys.stockPoints = SavePoints(sys.frame);
	sys.settings = sys.settings or {};
	systems[sys.key] = sys;
	tinsert(systemList, sys);
	if ( sys.reassert ) then
		hooksecurefunc(sys.frame, "SetPoint", function() Reassert(sys); end);
	end
	if ( editing ) then
		EditMode_RefreshOverlays();
	end
	return sys;
end

-- ====================================================================
-- action bars
-- ====================================================================
-- Each bar's buttons are anchored to an invisible holder, a sibling of the
-- buttons so both draw at the same scale. Unmoved, the holder sits exactly
-- where button 1 sat; moved, it is anchored to UIParent.

local hiddenAlpha = {};

local function SetButtonShown(button, shown)
	if ( shown ) then
		if ( hiddenAlpha[button] ) then
			button:SetAlpha(1);
			button:EnableMouse(true);
			hiddenAlpha[button] = nil;
		end
	elseif ( not hiddenAlpha[button] ) then
		-- alpha, not Hide: the action button code shows and hides them itself
		button:SetAlpha(0);
		button:EnableMouse(false);
		hiddenAlpha[button] = true;
	end
end

local function BarCount(sys)
	if ( sys.Count ) then
		return sys:Count();
	end
	return #sys.buttons;
end

local function LayoutBar(sys, data)
	local holder = sys.frame;
	local buttons = sys.buttons;
	local total = BarCount(sys);
	local shown = min(data.icons or total, total);
	if ( sys.fixedCount ) then
		shown = total;
	end
	shown = max(shown, 1);
	local lines = max(1, min(data.rows or 1, shown));
	local perLine = ceil(shown / lines);
	lines = ceil(shown / perLine);
	local vertical = (data.orientation or sys.orientation) == "V";
	local padding = data.padding or sys.padding;
	local size = sys.buttonSize;
	local step = size + padding;
	for i, button in ipairs(buttons) do
		local index = min(i, shown) - 1;
		local along, across = index % perLine, floor(index / perLine);
		local x, y;
		if ( vertical ) then
			x, y = across * step, -along * step;
		else
			x, y = along * step, -across * step;
		end
		button:SetScale(holder:GetScale());
		button:ClearAllPoints();
		button:SetPoint("TOPLEFT", holder, "TOPLEFT", x, y);
		if ( not sys.fixedCount ) then
			SetButtonShown(button, i <= shown);
		end
		if ( sys.twins ) then
			local twin = sys.twins[i];
			twin:SetScale(holder:GetScale());
			twin:ClearAllPoints();
			twin:SetPoint("CENTER", button, "CENTER", 0, 0);
			SetButtonShown(twin, i <= shown);
		end
	end
	local columns, rows = perLine, lines;
	if ( vertical ) then
		columns, rows = lines, perLine;
	end
	holder:SetWidth(columns * step - padding);
	holder:SetHeight(rows * step - padding);
	holder:Show();
	if ( sys.OnLayout ) then
		sys:OnLayout(data);
	end
end

local function UnlayoutBar(sys)
	for i, button in ipairs(sys.buttons) do
		button:SetScale(1);
		SetButtonShown(button, true);
		RestorePoints(button, sys.buttonPoints[i]);
		if ( sys.twins ) then
			local twin = sys.twins[i];
			twin:SetScale(1);
			SetButtonShown(twin, true);
			RestorePoints(twin, sys.twinPoints[i]);
		end
	end
	sys.frame:Hide();
	if ( sys.OnUnlayout ) then
		sys:OnUnlayout();
	end
end

local VISIBILITY_DRIVERS = {
	combat = "[combat] show; hide",
	nocombat = "[combat] hide; show",
	hidden = "hide",
};

local function UpdateBarVisibility(sys)
	if ( not sys.bar or InCombatLockdown() ) then
		return;
	end
	local mode = Setting(sys, "visibility", "always");
	local driver = VISIBILITY_DRIVERS[mode];
	if ( sys.driver ) then
		UnregisterStateDriver(sys.bar, "visibility");
		sys.driver = nil;
	end
	-- only drive a bar the player has turned on in the interface options
	if ( driver and sys.toggle and _G["SHOW_MULTI_ACTIONBAR_"..sys.toggle] ) then
		RegisterStateDriver(sys.bar, "visibility", driver);
		sys.driver = driver;
	elseif ( sys.toggle ) then
		if ( _G["SHOW_MULTI_ACTIONBAR_"..sys.toggle] ) then
			sys.bar:Show();
		end
	end
end

-- unmoved, a holder covers the buttons where stock code put them; with the
-- bar not yet touched that is also the box Edit Mode draws for it
local function FitHolderToButtons(sys)
	local holder, parent = sys.frame, sys.frame:GetParent();
	local left, right, top, bottom;
	for _, button in ipairs(sys.buttons) do
		local l, b, w, h = button:GetRect();
		if ( l and (button:IsShown() or not left) ) then
			left = min(left or l, l);
			right = max(right or l + w, l + w);
			bottom = min(bottom or b, b);
			top = max(top or b + h, b + h);
		end
	end
	local parentLeft, parentTop = parent:GetLeft(), parent:GetTop();
	if ( not left or not parentLeft ) then
		return;
	end
	-- buttons and holder share a parent, so these are the same units
	local scale = holder:GetScale();
	holder:ClearAllPoints();
	holder:SetPoint("TOPLEFT", parent, "TOPLEFT", (left - parentLeft) / scale, (top - parentTop) / scale);
	holder:SetWidth((right - left) / scale);
	holder:SetHeight((top - bottom) / scale);
end

local function NewBar(def)
	-- the holder is a sibling of the buttons: it shares the first button's parent
	local parent = def.buttons[1]:GetParent();
	local holder = CreateFrame("Frame", "CenturionEditMode"..def.key.."Holder", parent);
	holder:Hide();
	holder:SetWidth(1);
	holder:SetHeight(1);
	def.frame = holder;
	if ( def.protected == nil ) then
		def.protected = true;
	end
	def.buttonPoints = {};
	for i, button in ipairs(def.buttons) do
		def.buttonPoints[i] = SavePoints(button);
	end
	if ( def.twins ) then
		def.twinPoints = {};
		for i, twin in ipairs(def.twins) do
			def.twinPoints[i] = SavePoints(twin);
		end
	end
	-- unmoved: the top left of button 1, relative to the parent
	local first = def.buttons[1];
	local left, top = first:GetLeft(), first:GetTop();
	if ( left and parent:GetLeft() ) then
		def.homeX, def.homeY = left - parent:GetLeft(), top - parent:GetTop();
	else
		def.homeX, def.homeY = 0, 0;
	end
	holder:SetPoint("TOPLEFT", parent, "TOPLEFT", def.homeX, def.homeY);
	def.Home = function(sys)
		local scale = sys.frame:GetScale();
		sys.frame:ClearAllPoints();
		sys.frame:SetPoint("TOPLEFT", parent, "TOPLEFT", sys.homeX / scale, sys.homeY / scale);
	end;
	def.Restore = def.Restore or FitHolderToButtons;
	def.Fit = FitHolderToButtons;
	def.Layout = def.Layout or LayoutBar;
	def.Unlayout = def.Unlayout or UnlayoutBar;
	return def;
end

-- re-layout a bar that stock code re-anchored (stance bar on form changes)
local function RelayoutBar(sys)
	if ( not sys or not sys.touched ) then
		return;
	end
	if ( InCombatLockdown() ) then
		pendingApply = true;
		return;
	end
	local data = Data(sys);
	if ( data and sys.Layout ) then
		sys:Layout(data);
	end
end

local function ButtonList(prefix, count)
	local list = {};
	for i = 1, count do
		list[i] = _G[prefix..i];
	end
	return list;
end

local function NamedButtons(names)
	local list = {};
	for i, name in ipairs(names) do
		list[i] = _G[name];
	end
	return list;
end

-- ====================================================================
-- the main bar: Classic (moves the whole art bar) or Modern (no art; the
-- action buttons, micro menu, bags and experience bar each move on their own)
-- ====================================================================

local MAIN_ART = {
	"MainMenuBarTexture0", "MainMenuBarTexture1", "MainMenuBarTexture2", "MainMenuBarTexture3",
	"MainMenuBarLeftEndCap", "MainMenuBarRightEndCap", "MainMenuBarPageNumber",
	"BonusActionBarTexture0", "BonusActionBarTexture1",
	"ShapeshiftBarLeft", "ShapeshiftBarMiddle", "ShapeshiftBarRight",
	"SlidingActionBarTexture0", "SlidingActionBarTexture1",
	"PossessBackground1", "PossessBackground2",
};
local MAIN_ART_BUTTONS = { "ActionBarUpButton", "ActionBarDownButton" };

local function ModernStyle()
	local data = working.MainBar;
	return data and data.style == "modern";
end

local artHidden = false;
local function SetMainArtHidden(hide)
	if ( hide == artHidden ) then
		return;
	end
	artHidden = hide;
	local alpha = hide and 0 or 1;
	for _, name in ipairs(MAIN_ART) do
		local region = _G[name];
		if ( region ) then
			region:SetAlpha(alpha);
		end
	end
	for _, name in ipairs(MAIN_ART_BUTTONS) do
		local button = _G[name];
		if ( button ) then
			button:SetAlpha(alpha);
			button:EnableMouse(not hide);
		end
	end
	-- the empty 1024-wide bar would still eat clicks on the world
	if ( not InCombatLockdown() ) then
		MainMenuBar:EnableMouse(not hide);
	end
end

local MICRO_BUTTONS = {
	"CharacterMicroButton", "SpellbookMicroButton", "TalentMicroButton", "AchievementMicroButton",
	"QuestLogMicroButton", "SocialsMicroButton", "PVPMicroButton", "LFDMicroButton",
	"MainMenuMicroButton", "HelpMicroButton",
};
local BAG_BUTTONS = {
	"MainMenuBarBackpackButton", "CharacterBag0Slot", "CharacterBag1Slot", "CharacterBag2Slot", "CharacterBag3Slot",
};

-- ====================================================================
-- settings
-- ====================================================================
-- { type = "slider", key, label, min, max, step, default, format, percent }
-- { type = "choice", key, label, default, choices = { {value, text}, ... } }
-- { type = "check",  label, Get(sys), Set(sys, on) }      (not saved in the layout)
-- default may be a function(sys). store = "<system key>" keeps the value
-- on another system (the main bar style is shown on two boxes).

local SIZE = { type = "slider", key = "scale", label = "Size", min = 50, max = 200, step = 5,
	default = 1, percent = true, format = "%d%%" };
local ORIENTATION = { type = "choice", key = "orientation", label = "Orientation",
	choices = { { "H", "Horizontal" }, { "V", "Vertical" } } };
local function Rows(max) return { type = "slider", key = "rows", label = "Rows / columns", min = 1, max = max, step = 1, default = 1, format = "%d" }; end
local function Icons(max) return { type = "slider", key = "icons", label = "Icons", min = 1, max = max, step = 1, default = max, format = "%d" }; end
local function Padding(default) return { type = "slider", key = "padding", label = "Icon padding", min = 0, max = 16, step = 1, default = default, format = "%d" }; end
local VISIBILITY = { type = "choice", key = "visibility", label = "Bar visible", default = "always",
	choices = { { "always", "Always" }, { "combat", "In combat" }, { "nocombat", "Out of combat" }, { "hidden", "Hidden" } } };

local function ModernOnly(sys) return ModernStyle(); end

local STYLE = { type = "choice", key = "style", store = "MainBar", label = "Style", default = "classic",
	choices = { { "classic", "Classic (with art)" }, { "modern", "Modern (no art)" } } };

local function BarToggle(index)
	return { type = "check", label = "Show this bar",
		Get = function() return _G["SHOW_MULTI_ACTIONBAR_"..index] and true or false; end,
		Set = function(sys, on)
			_G["SHOW_MULTI_ACTIONBAR_"..index] = on and "1" or nil;
			InterfaceOptions_UpdateMultiActionBars();
			UpdateBarVisibility(sys);
		end,
	};
end

-- ====================================================================
-- built-in systems (registered at PLAYER_LOGIN, once stock layout exists)
-- ====================================================================

local function RegisterBuiltins()
	-- Action Bar 1 ---------------------------------------------------------
	-- Classic style: the box is the whole art bar (MainMenuBar) and moves
	-- it as one piece. Modern style: the art goes, the twelve buttons get
	-- their own holder, and the micro menu, bags and experience bar each get
	-- a box of their own.
	RegisterSystem({
		key = "ClassicBar", name = "Action Bar 1",
		frame = MainMenuBar, protected = true,
		regionTL = MainMenuBarArtFrame,
		settings = { STYLE, SIZE },
		Available = function() return not ModernStyle(); end,
	});
	local mainBar = NewBar({
		key = "MainBar", name = "Action Bar 1",
		buttons = ButtonList("ActionButton", 12),
		twins = ButtonList("BonusActionButton", 12),   -- the stance/stealth page, drawn on top
		buttonSize = 36, padding = 6, orientation = "H",
		settings = { STYLE, SIZE, ORIENTATION, Rows(4), Icons(12), Padding(6) },
		Available = ModernOnly,
	});
	mainBar.OnLayout = function() SetMainArtHidden(true); end;
	mainBar.OnUnlayout = function() SetMainArtHidden(false); end;
	RegisterSystem(mainBar);
	RegisterSystem({
		key = "XPBar", name = "Experience Bar",
		frame = MainMenuBar, protected = true,
		regionTL = MainMenuExpBar,
		settings = { SIZE },
		Available = ModernOnly,
	});
	-- stock code slides MainMenuBar and the right bar out for vehicles and
	-- back in at their stock spots; put them back where the layout has them
	local function AfterVehicleSlide()
		if ( InCombatLockdown() ) then
			pendingApply = true;
		else
			ApplyAll();
		end
	end
	hooksecurefunc("MainMenuBar_AnimFinished", AfterVehicleSlide);
	hooksecurefunc("MainMenuBar_UnlockAB", AfterVehicleSlide);

	-- micro menu and bags (Modern style) -----------------------------------
	-- not protected; micro buttons are 28x58 with 22px of empty art on top
	local micro = NewBar({
		key = "MicroMenu", name = "Micro Menu",
		buttons = NamedButtons(MICRO_BUTTONS),
		protected = false,
		settings = { SIZE, ORIENTATION, Rows(5) },
		Available = ModernOnly,
	});
	micro.Layout = function(sys, data)
		if ( UnitHasVehicleUI("player") ) then
			return;   -- the vehicle bar has them
		end
		local holder = sys.frame;
		local vertical = (data.orientation or "H") == "V";
		local count = #sys.buttons;
		local lines = max(1, min(data.rows or 1, count));
		local perLine = ceil(count / lines);
		lines = ceil(count / perLine);
		for i, button in ipairs(sys.buttons) do
			local along, across = (i - 1) % perLine, floor((i - 1) / perLine);
			local x, y;
			if ( vertical ) then
				x, y = across * 25, -along * 36;
			else
				x, y = along * 25, -across * 36;
			end
			button:SetScale(holder:GetScale());
			button:ClearAllPoints();
			button:SetPoint("TOPLEFT", holder, "TOPLEFT", x, y + 22);
		end
		local columns, rows = perLine, lines;
		if ( vertical ) then
			columns, rows = lines, perLine;
		end
		holder:SetWidth((columns - 1) * 25 + 28);
		holder:SetHeight(rows * 36);
		holder:Show();
	end;
	RegisterSystem(micro);
	-- leaving a vehicle puts the micro buttons back on the art bar
	hooksecurefunc("VehicleMenuBar_MoveMicroButtons", function(skinName)
		if ( not skinName ) then
			RelayoutBar(systems.MicroMenu);
		end
	end);

	-- bags, left to right as on the stock bar: bag 3 .. bag 0, then the backpack
	local bagButtons = {};
	for i = #BAG_BUTTONS, 1, -1 do
		tinsert(bagButtons, _G[BAG_BUTTONS[i]]);
	end
	local bags = NewBar({
		key = "Bags", name = "Bags",
		buttons = bagButtons,
		protected = false,
		settings = { SIZE, ORIENTATION, Padding(4) },
		Available = ModernOnly,
	});
	bags.Layout = function(sys, data)
		local holder = sys.frame;
		local vertical = (data.orientation or "H") == "V";
		local padding = data.padding or 4;
		local offset, across = 0, 0;
		for _, button in ipairs(sys.buttons) do
			across = max(across, button:GetWidth());
		end
		for _, button in ipairs(sys.buttons) do
			local size = button:GetWidth();
			button:SetScale(holder:GetScale());
			button:ClearAllPoints();
			if ( vertical ) then
				button:SetPoint("TOP", holder, "TOP", 0, -offset);
			else
				button:SetPoint("LEFT", holder, "LEFT", offset, 0);
			end
			offset = offset + size + padding;
		end
		offset = offset - padding;
		if ( vertical ) then
			holder:SetWidth(across);
			holder:SetHeight(offset);
		else
			holder:SetWidth(offset);
			holder:SetHeight(across);
		end
		holder:Show();
	end;
	RegisterSystem(bags);

	-- the other action bars --------------------------------------------------
	local multiBars = {
		{ "MultiBarBottomLeft", "Action Bar 2", 1, "H" },
		{ "MultiBarBottomRight", "Action Bar 3", 2, "H" },
		{ "MultiBarRight", "Action Bar 4", 3, "V" },
		{ "MultiBarLeft", "Action Bar 5", 4, "V" },
	};
	for _, info in ipairs(multiBars) do
		local barName, label, toggle, orientation = unpack(info);
		local bar = NewBar({
			key = barName, name = label,
			buttons = ButtonList(barName.."Button", 12),
			bar = _G[barName], toggle = toggle,
			buttonSize = 36, padding = 6, orientation = orientation,
			settings = { BarToggle(toggle), VISIBILITY, SIZE, ORIENTATION, Rows(12), Icons(12), Padding(6) },
		});
		bar.OnApply = function(sys) UpdateBarVisibility(sys); end;
		bar.Restore = function(sys)
			FitHolderToButtons(sys);
			UpdateBarVisibility(sys);
		end;
		RegisterSystem(bar);
	end
	-- turning a bar on or off in the interface options shows or hides it
	hooksecurefunc("MultiActionBar_Update", function()
		for _, info in ipairs(multiBars) do
			local sys = systems[info[1]];
			if ( sys.driver or Setting(sys, "visibility", "always") ~= "always" ) then
				UpdateBarVisibility(sys);
			end
		end
	end);

	RegisterSystem(NewBar({
		key = "PetBar", name = "Pet Bar",
		buttons = ButtonList("PetActionButton", 10),
		buttonSize = 30, padding = 8, orientation = "H",
		settings = { SIZE, ORIENTATION, Rows(10), Padding(8) },
	}));
	RegisterSystem(NewBar({
		key = "StanceBar", name = "Stance Bar",
		buttons = ButtonList("ShapeshiftButton", 10),
		buttonSize = 30, padding = 7, orientation = "H",
		Count = function() return max(GetNumShapeshiftForms(), 1); end,
		settings = { SIZE, ORIENTATION, Rows(10), Padding(7) },
	}));
	-- a form change re-anchors stance button 1
	hooksecurefunc("ShapeshiftBar_Update", function() RelayoutBar(systems.StanceBar); end);

	-- unit frames --------------------------------------------------------
	RegisterSystem({ key = "PlayerFrame", name = "Player Frame", frame = PlayerFrame,
		protected = true, reassert = true, settings = { SIZE } });
	RegisterSystem({ key = "TargetFrame", name = "Target Frame", frame = TargetFrame,
		protected = true, reassert = true, settings = { SIZE } });
	RegisterSystem({ key = "FocusFrame", name = "Focus Frame", frame = FocusFrame,
		protected = true, reassert = true, settings = { SIZE } });
	RegisterSystem({ key = "PartyFrames", name = "Party Frames", frame = PartyMemberFrame1,
		regionTL = PartyMemberFrame1, regionBR = PartyMemberFrame4,
		scaleFrames = { PartyMemberFrame1, PartyMemberFrame2, PartyMemberFrame3, PartyMemberFrame4 },
		protected = true, reassert = true, settings = { SIZE } });

	-- the rest of the HUD ------------------------------------------------
	RegisterSystem({ key = "Minimap", name = "Minimap", frame = MinimapCluster,
		reassert = true, settings = { SIZE } });
	-- every buff, debuff and weapon enchant hangs off ConsolidatedBuffs; the
	-- box covers two rows of buffs and a row of debuffs to its left
	local buffArea = CreateFrame("Frame", "CenturionEditModeBuffArea", ConsolidatedBuffs);
	buffArea:SetPoint("TOPRIGHT", ConsolidatedBuffs, "TOPRIGHT", 0, 0);
	buffArea:SetWidth(BUFFS_PER_ROW * 38);
	buffArea:SetHeight(120);
	RegisterSystem({ key = "Buffs", name = "Buffs and Debuffs", frame = ConsolidatedBuffs,
		regionTL = buffArea,
		scaleFrames = { ConsolidatedBuffs, BuffFrame, TemporaryEnchantFrame },
		reassert = true, settings = { SIZE } });
	RegisterSystem({ key = "CastBar", name = "Cast Bar", frame = CastingBarFrame,
		managed = true, settings = { SIZE } });
	local watch = RegisterSystem({ key = "Objectives", name = "Quest Tracker", frame = WatchFrame,
		reassert = true,
		settings = { SIZE, { type = "slider", key = "height", label = "Height", min = 150, max = 800,
			step = 10, format = "%d", default = function() return floor(WatchFrame:GetHeight() + 0.5); end } } });
	-- the size a layout changed goes back when the layout stops using it
	local function KeepSize(sys, frame)
		if ( not sys.stockSize ) then
			sys.stockSize = { frame:GetWidth(), frame:GetHeight() };
		end
	end
	local function GiveSizeBack(sys, frame)
		if ( sys.stockSize ) then
			placing = true;
			frame:SetWidth(sys.stockSize[1]);
			frame:SetHeight(sys.stockSize[2]);
			placing = false;
			sys.stockSize = nil;
		end
	end
	watch.OnApply = function(sys, data)
		if ( data.height ) then
			KeepSize(sys, WatchFrame);
			placing = true;
			WatchFrame:SetHeight(data.height);
			placing = false;
		else
			GiveSizeBack(sys, WatchFrame);
		end
	end;
	watch.Restore = function(sys) GiveSizeBack(sys, WatchFrame); end;
	local chat = RegisterSystem({ key = "Chat", name = "Chat Frame", frame = ChatFrame1,
		managed = true, reassert = true,
		settings = { SIZE,
			{ type = "slider", key = "width", label = "Width", min = 296, max = 800, step = 2, format = "%d",
				default = function() return floor(ChatFrame1:GetWidth() + 0.5); end },
			{ type = "slider", key = "height", label = "Height", min = 120, max = 600, step = 2, format = "%d",
				default = function() return floor(ChatFrame1:GetHeight() + 0.5); end } } });
	chat.OnApply = function(sys, data)
		if ( data.width or data.height ) then
			KeepSize(sys, ChatFrame1);
			placing = true;
			ChatFrame1:SetWidth(data.width or sys.stockSize[1]);
			ChatFrame1:SetHeight(data.height or sys.stockSize[2]);
			placing = false;
		else
			-- the last layout sized it, this one doesn't
			GiveSizeBack(sys, ChatFrame1);
		end
		FCF_DockUpdate();
	end;
	chat.Restore = function(sys)
		GiveSizeBack(sys, ChatFrame1);
		FCF_DockUpdate();
	end;

	-- Centurion's own HUD --------------------------------------------------
	if ( CenturionPlayerComboFrame ) then
		RegisterSystem({ key = "ComboPoints", name = "Combo Points", frame = CenturionPlayerComboFrame,
			settings = { SIZE },
			Available = function()
				local _, class = UnitClass("player");
				return class == "ROGUE" or class == "DRUID";
			end });
	end
end

-- ====================================================================
-- layouts
-- ====================================================================

local function IsPreset(name)
	return PRESETS[name] ~= nil;
end

local function ActiveName()
	local name = db.active[CharacterKey()];
	if ( name and (db.layouts[name] or IsPreset(name)) ) then
		return name;
	end
	return CLASSIC;
end

local function LoadWorking()
	local name = ActiveName();
	working = CopyTable(PRESETS[name] or db.layouts[name]);
	dirty = false;
end

local function LayoutLabel(name)
	if ( name == CLASSIC ) then
		return CLASSIC.." |cff808080(default)|r";
	elseif ( IsPreset(name) ) then
		return name.." |cff808080(preset)|r";
	end
	return name;
end

-- a layout saved under a preset's name before that preset existed
local function MovePresetNamedLayouts()
	for name in pairs(PRESETS) do
		if ( db.layouts[name] ) then
			local new, n = name.." (mine)", 1;
			while ( db.layouts[new] or IsPreset(new) ) do
				n = n + 1;
				new = name.." (mine "..n..")";
			end
			db.layouts[new] = db.layouts[name];
			db.layouts[name] = nil;
			for character, layout in pairs(db.active) do
				if ( layout == name ) then
					db.active[character] = new;
				end
			end
		end
	end
end

local function SetActive(name)
	if ( name == CLASSIC ) then
		db.active[CharacterKey()] = nil;
	else
		db.active[CharacterKey()] = name;
	end
	LoadWorking();
	ApplyAll();
end

local function SortedLayoutNames()
	local names = {};
	for name in pairs(db.layouts) do
		tinsert(names, name);
	end
	sort(names);
	return names;
end

local function ValidName(name)
	name = strtrim(name or "");
	if ( name == "" or db.layouts[name] ) then
		return nil;
	end
	for preset in pairs(PRESETS) do
		if ( strlower(name) == strlower(preset) ) then
			return nil;
		end
	end
	return name;
end

local function SaveWorkingAs(name)
	db.layouts[name] = CopyTable(working);
	db.active[CharacterKey()] = name;
	dirty = false;
end

local function SaveWorking()
	local name = ActiveName();
	if ( IsPreset(name) ) then
		StaticPopup_Show("CENTURION_EDITMODE_NEW_LAYOUT", nil, nil, { copy = true });
		return false;
	end
	SaveWorkingAs(name);
	return true;
end

local function MarkDirty()
	dirty = true;
	if ( Manager ) then
		Manager.Refresh();
	end
end

-- ====================================================================
-- the edit mode screen
-- ====================================================================

OverlayParent = CreateFrame("Frame", "CenturionEditModeOverlays", UIParent);
OverlayParent:SetAllPoints(UIParent);
OverlayParent:SetFrameStrata("HIGH");
OverlayParent:Hide();

-- grid -------------------------------------------------------------------
Grid = CreateFrame("Frame", "CenturionEditModeGrid", UIParent);
Grid:SetAllPoints(UIParent);
Grid:SetFrameStrata("BACKGROUND");
Grid:Hide();
Grid.lines = {};

local function GridSpacing()
	return db and db.gridSpacing or 40;
end

local function DrawGrid()
	for _, line in ipairs(Grid.lines) do
		line:Hide();
	end
	local spacing = GridSpacing();
	local width, height = UIParent:GetWidth(), UIParent:GetHeight();
	local used = 0;
	local function Line(vertical, offset, center)
		used = used + 1;
		local line = Grid.lines[used];
		if ( not line ) then
			line = Grid:CreateTexture(nil, "BACKGROUND");
			Grid.lines[used] = line;
		end
		line:ClearAllPoints();
		if ( vertical ) then
			line:SetWidth(center and 2 or 1);
			line:SetPoint("TOP", Grid, "TOP", offset, 0);
			line:SetPoint("BOTTOM", Grid, "BOTTOM", offset, 0);
		else
			line:SetHeight(center and 2 or 1);
			line:SetPoint("LEFT", Grid, "LEFT", 0, offset);
			line:SetPoint("RIGHT", Grid, "RIGHT", 0, offset);
		end
		if ( center ) then
			line:SetTexture(1, 0.3, 0.3, 0.55);
		else
			line:SetTexture(1, 1, 1, 0.12);
		end
		line:Show();
	end
	Line(true, 0, true);
	Line(false, 0, true);
	for offset = spacing, width / 2, spacing do
		Line(true, offset);
		Line(true, -offset);
	end
	for offset = spacing, height / 2, spacing do
		Line(false, offset);
		Line(false, -offset);
	end
end

local function UpdateGrid()
	if ( editing and db.showGrid ) then
		DrawGrid();
		Grid:Show();
	else
		Grid:Hide();
	end
end

-- snapping -----------------------------------------------------------------
local function SnapAxis(low, size, targets)
	local best, bestDistance = 0, SNAP_DISTANCE + 1;
	local edges = { low, low + size / 2, low + size };
	for _, target in ipairs(targets) do
		for _, edge in ipairs(edges) do
			local distance = abs(target - edge);
			if ( distance < bestDistance ) then
				best, bestDistance = target - edge, distance;
			end
		end
	end
	if ( bestDistance <= SNAP_DISTANCE ) then
		return best;
	end
	return 0;
end

local function SnapTargets(except)
	local width, height = UIParent:GetWidth(), UIParent:GetHeight();
	local xs, ys = { 0, width / 2, width }, { 0, height / 2, height };
	if ( db.showGrid ) then
		local spacing = GridSpacing();
		for offset = spacing, width / 2, spacing do
			tinsert(xs, width / 2 + offset);
			tinsert(xs, width / 2 - offset);
		end
		for offset = spacing, height / 2, spacing do
			tinsert(ys, height / 2 + offset);
			tinsert(ys, height / 2 - offset);
		end
	end
	for _, sys in ipairs(systemList) do
		if ( sys ~= except and sys.overlay and sys.overlay:IsShown() ) then
			local left, bottom, w, h = RectOf(sys.overlay);
			if ( left ) then
				tinsert(xs, left); tinsert(xs, left + w / 2); tinsert(xs, left + w);
				tinsert(ys, bottom); tinsert(ys, bottom + h / 2); tinsert(ys, bottom + h);
			end
		end
	end
	return xs, ys;
end

-- overlays -------------------------------------------------------------------
local COLOR_NORMAL = { 0.15, 0.45, 1, 0.22, 0.35, 0.65, 1, 0.9 };
local COLOR_HOVER = { 0.15, 0.45, 1, 0.38, 0.5, 0.78, 1, 1 };
local COLOR_SELECTED = { 1, 0.75, 0, 0.3, 1, 0.82, 0, 1 };

local function PaintOverlay(overlay)
	local color = COLOR_NORMAL;
	if ( overlay.sys == selected ) then
		color = COLOR_SELECTED;
	elseif ( overlay.hover ) then
		color = COLOR_HOVER;
	end
	overlay.fill:SetTexture(color[1], color[2], color[3], color[4]);
	for _, edge in ipairs(overlay.edges) do
		edge:SetTexture(color[5], color[6], color[7], color[8]);
	end
end

local function RepaintOverlays()
	for _, sys in ipairs(systemList) do
		if ( sys.overlay ) then
			PaintOverlay(sys.overlay);
		end
	end
end

local Select, Target;

local function Overlay_OnUpdate(self)
	if ( not self.dragStart ) then
		return;
	end
	local scale = UIParent:GetEffectiveScale();
	local cursorX, cursorY = GetCursorPosition();
	cursorX, cursorY = cursorX / scale, cursorY / scale;
	local dx, dy = cursorX - self.dragStart[1], cursorY - self.dragStart[2];
	if ( not self.dragging ) then
		if ( abs(dx) < DRAG_THRESHOLD and abs(dy) < DRAG_THRESHOLD ) then
			return;
		end
		self.dragging = true;
		local sys = self.sys;
		if ( not sys.touched ) then
			-- first move: take it over where it stands (bars get their holder
			-- layout here), then measure again
			local data = DataFor(sys);
			SetAnchor(data, AnchorFromRect(unpack(self.frameRect)));
			PlaceSystem(sys, data);
			self.boxRect = { RectOf(self) };
			self.frameRect = { RectOf(sys.frame) };
			if ( not self.boxRect[1] or not self.frameRect[1] ) then
				self.dragStart = nil;
				return;
			end
		end
	end
	local sys = self.sys;
	local box = self.boxRect;
	if ( db.snap and not IsShiftKeyDown() ) then
		local xs, ys = SnapTargets(sys);
		dx = dx + SnapAxis(box[1] + dx, box[3], xs);
		dy = dy + SnapAxis(box[2] + dy, box[4], ys);
	end
	local frameRect = self.frameRect;
	local data = DataFor(sys);
	SetAnchor(data, AnchorFromRect(frameRect[1] + dx, frameRect[2] + dy, frameRect[3], frameRect[4]));
	if ( sys.managed ) then
		sys.frame.ignoreFramePositionManager = true;
	end
	sys.touched = true;
	PlaceFrame(sys.frame, data.point, data.x, data.y);
	if ( sys.OnApply ) then
		sys:OnApply(data);
	end
end

local function Overlay_OnMouseDown(self, button)
	if ( button ~= "LeftButton" or InCombatLockdown() ) then
		return;
	end
	local scale = UIParent:GetEffectiveScale();
	local cursorX, cursorY = GetCursorPosition();
	self.dragStart = { cursorX / scale, cursorY / scale };
	self.boxRect = { RectOf(self) };
	self.frameRect = { RectOf(self.sys.frame) };
	self.dragging = false;
	if ( not self.boxRect[1] or not self.frameRect[1] ) then
		self.dragStart = nil;
	end
end

local function Overlay_OnMouseUp(self, button)
	if ( button ~= "LeftButton" ) then
		return;
	end
	local dragged = self.dragging;
	self.dragStart, self.dragging = nil, nil;
	if ( dragged ) then
		-- the first move of a managed frame was at its stock scale
		ApplySystem(self.sys);
		MarkDirty();
		Select(self.sys);
	elseif ( selected == self.sys ) then
		Select(nil);
	else
		Select(self.sys);
	end
end

local function MakeOverlay(sys)
	local overlay = CreateFrame("Button", nil, OverlayParent);
	overlay.sys = sys;
	overlay:SetFrameStrata("HIGH");
	overlay:EnableMouse(true);
	overlay.fill = overlay:CreateTexture(nil, "BACKGROUND");
	overlay.fill:SetAllPoints(overlay);
	overlay.edges = {};
	for i, sides in ipairs({ { "TOPLEFT", "TOPRIGHT", true }, { "BOTTOMLEFT", "BOTTOMRIGHT", true },
			{ "TOPLEFT", "BOTTOMLEFT" }, { "TOPRIGHT", "BOTTOMRIGHT" } }) do
		local edge = overlay:CreateTexture(nil, "BORDER");
		edge:SetPoint(sides[1], overlay, sides[1]);
		edge:SetPoint(sides[2], overlay, sides[2]);
		if ( sides[3] ) then
			edge:SetHeight(1);
		else
			edge:SetWidth(1);
		end
		overlay.edges[i] = edge;
	end
	overlay.label = overlay:CreateFontString(nil, "OVERLAY", "GameFontHighlight");
	overlay.label:SetPoint("CENTER");
	overlay.label:SetText(sys.name);
	overlay:SetScript("OnMouseDown", Overlay_OnMouseDown);
	overlay:SetScript("OnMouseUp", Overlay_OnMouseUp);
	overlay:SetScript("OnUpdate", Overlay_OnUpdate);
	overlay:SetScript("OnEnter", function(self) self.hover = true; PaintOverlay(self); end);
	overlay:SetScript("OnLeave", function(self) self.hover = nil; PaintOverlay(self); end);
	sys.overlay = overlay;
	return overlay;
end

function EditMode_RefreshOverlays()
	for _, sys in ipairs(systemList) do
		local overlay = sys.overlay or MakeOverlay(sys);
		-- an untouched bar's holder is sized to its stock buttons for the box
		if ( editing and sys.Fit and not sys.touched and not InCombatLockdown() ) then
			sys:Fit();
		end
		overlay:ClearAllPoints();
		if ( editing and IsAvailable(sys) and sys.regionTL:GetLeft() ) then
			overlay:SetPoint("TOPLEFT", sys.regionTL, "TOPLEFT");
			overlay:SetPoint("BOTTOMRIGHT", sys.regionBR, "BOTTOMRIGHT");
			-- labels fit inside small boxes, with the name shrunk if needed
			overlay.label:SetWidth(max(overlay:GetWidth() - 4, 40));
			overlay:Show();
		else
			overlay:Hide();
		end
	end
	RepaintOverlays();
end

-- ====================================================================
-- the settings window for the selected frame
-- ====================================================================

local function DialogBackdrop(frame)
	frame:SetBackdrop({
		bgFile = "Interface\\DialogFrame\\UI-DialogBox-Background",
		edgeFile = "Interface\\DialogFrame\\UI-DialogBox-Border",
		tile = true, tileSize = 32, edgeSize = 32,
		insets = { left = 11, right = 12, top = 12, bottom = 11 },
	});
end

local function DialogHeader(frame, text, width)
	local header = frame:CreateTexture(nil, "ARTWORK");
	header:SetTexture("Interface\\DialogFrame\\UI-DialogBox-Header");
	header:SetWidth(width);
	header:SetHeight(64);
	header:SetPoint("TOP", frame, "TOP", 0, 12);
	local title = frame:CreateFontString(nil, "OVERLAY", "GameFontNormal");
	title:SetPoint("TOP", header, "TOP", 0, -14);
	title:SetText(text);
	return title;
end

local function MakeDialog(name, width, height, titleText)
	local frame = CreateFrame("Frame", name, UIParent);
	frame:SetWidth(width);
	frame:SetHeight(height);
	frame:SetFrameStrata("DIALOG");
	frame:SetToplevel(true);
	frame:EnableMouse(true);
	frame:SetMovable(true);
	frame:SetClampedToScreen(true);
	frame:RegisterForDrag("LeftButton");
	frame:SetScript("OnDragStart", frame.StartMoving);
	frame:SetScript("OnDragStop", frame.StopMovingOrSizing);
	DialogBackdrop(frame);
	frame.title = DialogHeader(frame, titleText, 256);
	frame:Hide();
	return frame;
end

Settings = MakeDialog("CenturionEditModeSettings", 300, 200, "");
local settingsClose = CreateFrame("Button", nil, Settings, "UIPanelCloseButton");
settingsClose:SetPoint("TOPRIGHT", Settings, "TOPRIGHT", -4, -4);
settingsClose:SetScript("OnClick", function() Select(nil); end);
Settings.pages = {};

local controlCount = 0;
local function ControlName()
	controlCount = controlCount + 1;
	return "CenturionEditModeControl"..controlCount;
end

local function ChangeSetting(sys, key, value)
	local data = DataFor(sys);
	data[key] = value;
	if ( InCombatLockdown() ) then
		pendingApply = true;
	elseif ( key == "style" ) then
		ApplyAll();       -- the style decides which boxes exist
	else
		ApplySystem(sys);
	end
	MarkDirty();
	EditMode_RefreshOverlays();
	if ( key == "style" ) then
		Select(value == "modern" and systems.MainBar or systems.ClassicBar);
	else
		Settings.Refresh();
	end
end

-- the system a setting is saved on
Target = function(def, sys)
	sys = sys or Settings.sys;
	if ( def.store ) then
		return systems[def.store];
	end
	return sys;
end;

local function MakeSlider(page, def, y)
	local slider = CreateFrame("Slider", ControlName(), page, "OptionsSliderTemplate");
	slider:SetWidth(230);
	slider:SetPoint("TOPLEFT", page, "TOPLEFT", 4, y);
	slider:SetMinMaxValues(def.min, def.max);
	slider:SetValueStep(def.step);
	_G[slider:GetName().."Low"]:SetText(format(def.format, def.min));
	_G[slider:GetName().."High"]:SetText(format(def.format, def.max));
	slider.Load = function(self, sys)
		local value = Setting(sys, def.key, def.default);
		if ( def.percent ) then
			value = value * 100;
		end
		self.loading = true;
		self:SetValue(value);
		self.loading = nil;
		_G[self:GetName().."Text"]:SetText(def.label..": |cffffffff"..format(def.format, value).."|r");
	end;
	slider:SetScript("OnValueChanged", function(self, value)
		value = floor(value / def.step + 0.5) * def.step;
		_G[self:GetName().."Text"]:SetText(def.label..": |cffffffff"..format(def.format, value).."|r");
		if ( not self.loading and Settings.sys ) then
			if ( def.percent ) then
				value = value / 100;
			end
			ChangeSetting(Target(def), def.key, value);
		end
	end);
	slider.SetUsable = function(self, usable)
		if ( usable ) then
			BlizzardOptionsPanel_Slider_Enable(self);
		else
			BlizzardOptionsPanel_Slider_Disable(self);
		end
	end;
	return slider;
end

local function MakeChoice(page, def, y)
	local label = page:CreateFontString(nil, "ARTWORK", "GameFontNormalSmall");
	label:SetPoint("LEFT", page, "TOPLEFT", 0, y - 16);
	label:SetText(def.label);
	local dropDown = CreateFrame("Frame", ControlName(), page, "UIDropDownMenuTemplate");
	dropDown:SetPoint("LEFT", page, "TOPLEFT", 58, y - 18);
	UIDropDownMenu_SetWidth(dropDown, 140);
	local function OnPick(button, value)
		ChangeSetting(Target(def), def.key, value);
	end
	dropDown.Load = function(self, sys)
		local current = Setting(sys, def.key, def.default or def.choices[1][1]);
		UIDropDownMenu_Initialize(self, function()
			for _, choice in ipairs(def.choices) do
				local info = UIDropDownMenu_CreateInfo();
				info.text = choice[2];
				info.arg1 = choice[1];
				info.func = OnPick;
				info.checked = (choice[1] == current);
				UIDropDownMenu_AddButton(info);
			end
		end);
		for _, choice in ipairs(def.choices) do
			if ( choice[1] == current ) then
				UIDropDownMenu_SetText(self, choice[2]);
			end
		end
	end;
	dropDown.SetUsable = function(self, usable)
		if ( usable ) then
			UIDropDownMenu_EnableDropDown(self);
			label:SetFontObject("GameFontNormalSmall");
		else
			UIDropDownMenu_DisableDropDown(self);
			label:SetFontObject("GameFontDisableSmall");
		end
	end;
	return dropDown;
end

local function MakeCheck(page, def, y)
	local check = CreateFrame("CheckButton", ControlName(), page, "OptionsCheckButtonTemplate");
	check:SetPoint("TOPLEFT", page, "TOPLEFT", -4, y - 2);
	_G[check:GetName().."Text"]:SetText(def.label);
	check.Load = function(self, sys)
		self:SetChecked(def.Get(sys));
	end;
	check:SetScript("OnClick", function(self)
		if ( InCombatLockdown() ) then
			self:SetChecked(not self:GetChecked());
			return;
		end
		def.Set(Target(def), self:GetChecked() and true or false);
		EditMode_RefreshOverlays();
	end);
	check.SetUsable = function(self, usable)
		if ( usable ) then
			BlizzardOptionsPanel_CheckButton_Enable(self, true);
		else
			BlizzardOptionsPanel_CheckButton_Disable(self);
		end
	end;
	return check;
end

-- rows from the top of the page: a slider takes 57 (its label above, the
-- low/high numbers below), a drop-down 36, a checkbox 30
local function BuildPage(sys)
	local page = CreateFrame("Frame", nil, Settings);
	page:SetPoint("TOPLEFT", Settings, "TOPLEFT", 24, -30);
	page:SetPoint("BOTTOMRIGHT", Settings, "BOTTOMRIGHT", -24, 48);
	page.controls = {};
	local y = 0;
	for _, def in ipairs(sys.settings) do
		local control;
		if ( def.type == "slider" ) then
			control = MakeSlider(page, def, y - 22);
			y = y - 57;
		elseif ( def.type == "choice" ) then
			control = MakeChoice(page, def, y);
			y = y - 36;
		else
			control = MakeCheck(page, def, y);
			y = y - 30;
		end
		control.def = def;
		tinsert(page.controls, control);
	end
	page.height = 30 - y + 48;
	return page;
end

local settingsReset = CreateFrame("Button", "CenturionEditModeResetPosition", Settings, "UIPanelButtonTemplate");
settingsReset:SetWidth(150);
settingsReset:SetHeight(22);
settingsReset:SetPoint("BOTTOM", Settings, "BOTTOM", 0, 18);
settingsReset:SetText("Reset to Default");
settingsReset:SetScript("OnClick", function()
	local sys = Settings.sys;
	if ( not sys or InCombatLockdown() ) then
		return;
	end
	working[sys.key] = nil;
	ApplyAll();
	MarkDirty();
	EditMode_RefreshOverlays();
	-- resetting Modern's Action Bar 1 goes back to Classic style
	if ( not IsAvailable(sys) ) then
		Select(sys.key == "MainBar" and systems.ClassicBar or nil);
	else
		Settings.Refresh();
	end
	PlaySound("igMainMenuOptionCheckBoxOn");
end);

function Settings.Refresh()
	local sys = Settings.sys;
	for _, page in pairs(Settings.pages) do
		page:Hide();
	end
	if ( not sys ) then
		Settings:Hide();
		return;
	end
	local page = Settings.pages[sys.key];
	if ( not page ) then
		page = BuildPage(sys);
		Settings.pages[sys.key] = page;
	end
	Settings.title:SetText(sys.name);
	Settings:SetHeight(page.height);
	for _, control in ipairs(page.controls) do
		local target = Target(control.def, sys);
		control:Load(target);
		control:SetUsable(not control.def.Enabled or control.def.Enabled(target));
	end
	page:Show();
	Settings:Show();
end

Select = function(sys)
	selected = sys;
	Settings.sys = sys;
	if ( sys ) then
		PlaySound("igMainMenuOptionCheckBoxOn");
	end
	Settings.Refresh();
	RepaintOverlays();
end

-- ====================================================================
-- the Edit Mode window
-- ====================================================================

Manager = MakeDialog("CenturionEditModeManager", 330, 252, "Edit Mode");
Manager:SetPoint("TOP", UIParent, "TOP", 0, -70);
Settings:SetPoint("TOPLEFT", Manager, "TOPRIGHT", 6, 0);
tinsert(UISpecialFrames, "CenturionEditModeManager");

local layoutLabel = Manager:CreateFontString(nil, "ARTWORK", "GameFontNormal");
layoutLabel:SetPoint("TOPLEFT", Manager, "TOPLEFT", 24, -38);
layoutLabel:SetText("Layout");

local layoutDropDown = CreateFrame("Frame", "CenturionEditModeLayoutDropDown", Manager, "UIDropDownMenuTemplate");
layoutDropDown:SetPoint("LEFT", layoutLabel, "RIGHT", -6, -2);
UIDropDownMenu_SetWidth(layoutDropDown, 190);

local function SwitchLayout(_, name)
	CloseDropDownMenus();
	if ( name == ActiveName() and not dirty ) then
		return;
	end
	if ( dirty ) then
		StaticPopup_Show("CENTURION_EDITMODE_UNSAVED", nil, nil, { switchTo = name });
		return;
	end
	Select(nil);
	SetActive(name);
	EditMode_RefreshOverlays();
	Manager.Refresh();
end

local function LayoutMenu(self, level)
	local active = ActiveName();
	local info;
	for _, name in ipairs(PRESET_ORDER) do
		info = UIDropDownMenu_CreateInfo();
		info.text = LayoutLabel(name);
		info.arg1 = name;
		info.func = SwitchLayout;
		info.checked = (active == name);
		UIDropDownMenu_AddButton(info);
	end
	for _, name in ipairs(SortedLayoutNames()) do
		info = UIDropDownMenu_CreateInfo();
		info.text = name;
		info.arg1 = name;
		info.func = SwitchLayout;
		info.checked = (active == name);
		UIDropDownMenu_AddButton(info);
	end
	info = UIDropDownMenu_CreateInfo();
	info.text = "";
	info.disabled = true;
	info.notCheckable = true;
	UIDropDownMenu_AddButton(info);
	info = UIDropDownMenu_CreateInfo();
	info.text = "|cff20ff20New layout...|r";
	info.notCheckable = true;
	info.func = function() StaticPopup_Show("CENTURION_EDITMODE_NEW_LAYOUT", nil, nil, { copy = false }); end;
	UIDropDownMenu_AddButton(info);
	info = UIDropDownMenu_CreateInfo();
	info.text = "Copy this layout...";
	info.notCheckable = true;
	info.func = function() StaticPopup_Show("CENTURION_EDITMODE_NEW_LAYOUT", nil, nil, { copy = true }); end;
	UIDropDownMenu_AddButton(info);
	if ( not IsPreset(active) ) then
		info = UIDropDownMenu_CreateInfo();
		info.text = "Rename this layout...";
		info.notCheckable = true;
		info.func = function() StaticPopup_Show("CENTURION_EDITMODE_RENAME_LAYOUT", active); end;
		UIDropDownMenu_AddButton(info);
		info = UIDropDownMenu_CreateInfo();
		info.text = "|cffff4040Delete this layout|r";
		info.notCheckable = true;
		info.func = function() StaticPopup_Show("CENTURION_EDITMODE_DELETE_LAYOUT", active, nil, active); end;
		UIDropDownMenu_AddButton(info);
	end
end

local gridCheck = CreateFrame("CheckButton", "CenturionEditModeShowGrid", Manager, "OptionsCheckButtonTemplate");
gridCheck:SetPoint("TOPLEFT", layoutLabel, "BOTTOMLEFT", -4, -18);
CenturionEditModeShowGridText:SetText("Show grid");
gridCheck:SetScript("OnClick", function(self)
	db.showGrid = self:GetChecked() and true or false;
	UpdateGrid();
	Manager.Refresh();
end);

local snapCheck = CreateFrame("CheckButton", "CenturionEditModeSnap", Manager, "OptionsCheckButtonTemplate");
snapCheck:SetPoint("TOPLEFT", gridCheck, "BOTTOMLEFT", 0, -2);
CenturionEditModeSnapText:SetText("Snap to grid and frames");
snapCheck:SetScript("OnClick", function(self)
	db.snap = self:GetChecked() and true or false;
end);

local spacingSlider = CreateFrame("Slider", "CenturionEditModeGridSpacing", Manager, "OptionsSliderTemplate");
spacingSlider:SetWidth(120);
spacingSlider:SetPoint("LEFT", gridCheck, "RIGHT", 150, -2);
spacingSlider:SetMinMaxValues(20, 100);
spacingSlider:SetValueStep(5);
CenturionEditModeGridSpacingLow:SetText("");
CenturionEditModeGridSpacingHigh:SetText("");
spacingSlider:SetScript("OnValueChanged", function(self, value)
	value = floor(value / 5 + 0.5) * 5;
	CenturionEditModeGridSpacingText:SetText("Spacing: |cffffffff"..value.."|r");
	if ( db and not self.loading ) then
		db.gridSpacing = value;
		UpdateGrid();
	end
end);

local hint = Manager:CreateFontString(nil, "ARTWORK", "GameFontHighlightSmall");
hint:SetPoint("TOPLEFT", snapCheck, "BOTTOMLEFT", 4, -6);
hint:SetPoint("RIGHT", Manager, "RIGHT", -24, 0);
hint:SetJustifyH("LEFT");
hint:SetText("Drag a box to move that frame; click it for its settings. Hold Shift while dragging to place it freely.");

local statusText = Manager:CreateFontString(nil, "ARTWORK", "GameFontDisableSmall");
statusText:SetPoint("TOPLEFT", hint, "BOTTOMLEFT", 0, -6);
statusText:SetPoint("RIGHT", Manager, "RIGHT", -24, 0);
statusText:SetJustifyH("LEFT");

local revertButton = CreateFrame("Button", "CenturionEditModeRevert", Manager, "UIPanelButtonTemplate");
revertButton:SetWidth(130);
revertButton:SetHeight(22);
revertButton:SetPoint("BOTTOMLEFT", Manager, "BOTTOMLEFT", 22, 18);
revertButton:SetText("Revert Changes");
revertButton:SetScript("OnClick", function()
	if ( InCombatLockdown() ) then
		return;
	end
	LoadWorking();
	ApplyAll();
	Select(nil);
	EditMode_RefreshOverlays();
	Manager.Refresh();
end);

local saveButton = CreateFrame("Button", "CenturionEditModeSave", Manager, "UIPanelButtonTemplate");
saveButton:SetWidth(130);
saveButton:SetHeight(22);
saveButton:SetPoint("BOTTOMRIGHT", Manager, "BOTTOMRIGHT", -22, 18);
saveButton:SetText("Save");
saveButton:SetScript("OnClick", function()
	if ( SaveWorking() ) then
		PlaySound("igMainMenuOptionCheckBoxOn");
		Manager.Refresh();
	end
end);

local managerClose = CreateFrame("Button", nil, Manager, "UIPanelCloseButton");
managerClose:SetPoint("TOPRIGHT", Manager, "TOPRIGHT", -4, -4);

function Manager.Refresh()
	if ( not db ) then
		return;
	end
	local active = ActiveName();
	UIDropDownMenu_Initialize(layoutDropDown, LayoutMenu);
	UIDropDownMenu_SetText(layoutDropDown, LayoutLabel(active));
	gridCheck:SetChecked(db.showGrid);
	snapCheck:SetChecked(db.snap);
	spacingSlider.loading = true;
	spacingSlider:SetValue(GridSpacing());
	spacingSlider.loading = nil;
	CenturionEditModeGridSpacingText:SetText("Spacing: |cffffffff"..GridSpacing().."|r");
	if ( db.showGrid ) then
		BlizzardOptionsPanel_Slider_Enable(spacingSlider);
	else
		BlizzardOptionsPanel_Slider_Disable(spacingSlider);
	end
	if ( dirty ) then
		saveButton:Enable();
		revertButton:Enable();
		statusText:SetText("|cffffd200Unsaved changes.|r");
	else
		saveButton:Disable();
		revertButton:Disable();
		if ( active == CLASSIC ) then
			statusText:SetText("Classic is the standard layout. Change anything and save it under a new name.");
		elseif ( active == MODERN ) then
			statusText:SetText("Modern is WoW Forever's preset. Change anything and save it under a new name.");
		else
			statusText:SetText("All changes saved. Every character can pick this layout.");
		end
	end
end

-- open / close -------------------------------------------------------------

local function Close()
	editing = false;
	Select(nil);
	OverlayParent:Hide();
	UpdateGrid();
	EditMode_RefreshOverlays();
end

function CenturionEditMode_Open()
	if ( not db ) then
		return;
	end
	if ( InCombatLockdown() ) then
		UIErrorsFrame:AddMessage("Edit Mode can't be used in combat.", 1, 0.1, 0.1, 1);
		return;
	end
	if ( GameMenuFrame:IsShown() ) then
		HideUIPanel(GameMenuFrame);
	end
	editing = true;
	OverlayParent:Show();
	UpdateGrid();
	EditMode_RefreshOverlays();
	Manager.Refresh();
	Manager:Show();
end

-- closing with unsaved changes asks first (Escape included)
Manager:SetScript("OnHide", function()
	if ( editing and dirty and not InCombatLockdown() ) then
		StaticPopup_Show("CENTURION_EDITMODE_UNSAVED", nil, nil, { close = true });
		return;
	end
	Close();
end);

local function FinishUnsaved(data)
	if ( data.close ) then
		Close();
	elseif ( data.switchTo ) then
		Select(nil);
		SetActive(data.switchTo);
		EditMode_RefreshOverlays();
		Manager.Refresh();
	end
end

StaticPopupDialogs["CENTURION_EDITMODE_UNSAVED"] = {
	text = "You have unsaved Edit Mode changes.",
	button1 = SAVE,
	button2 = "Discard",
	OnAccept = function(self, data)
		if ( IsPreset(ActiveName()) ) then
			-- saving a preset needs a name; the layout switch waits for it
			StaticPopup_Show("CENTURION_EDITMODE_NEW_LAYOUT", nil, nil, { copy = true, after = data });
			return;
		end
		SaveWorking();
		FinishUnsaved(data);
	end,
	OnCancel = function(self, data)
		LoadWorking();
		ApplyAll();
		FinishUnsaved(data);
	end,
	timeout = 0,
	whileDead = 1,
	hideOnEscape = false,
};

local function NewLayoutAccept(self, data)
	local name = ValidName(self.editBox:GetText());
	if ( not name ) then
		Print("Pick a name that isn't Classic, Modern or already used.");
		return true;   -- keep the popup open
	end
	if ( not data.copy ) then
		working = {};
		ApplyAll();
	end
	SaveWorkingAs(name);
	Select(nil);
	EditMode_RefreshOverlays();
	Manager.Refresh();
	if ( data.after ) then
		FinishUnsaved(data.after);
	end
end

StaticPopupDialogs["CENTURION_EDITMODE_NEW_LAYOUT"] = {
	text = "Name for the new layout:",
	button1 = ACCEPT,
	button2 = CANCEL,
	hasEditBox = 1,
	maxLetters = 32,
	OnAccept = NewLayoutAccept,
	EditBoxOnEnterPressed = function(self, data)
		local parent = self:GetParent();
		if ( not NewLayoutAccept(parent, parent.data) ) then
			parent:Hide();
		end
	end,
	EditBoxOnEscapePressed = function(self) self:GetParent():Hide(); end,
	OnShow = function(self) self.editBox:SetText(""); self.editBox:SetFocus(); end,
	OnCancel = function(self, data)
		-- closing with unsaved Classic changes waited on this name
		if ( data and data.after and data.after.close ) then
			Manager:Show();
		end
	end,
	timeout = 0,
	whileDead = 1,
	hideOnEscape = 1,
};

local function RenameAccept(self)
	local old = ActiveName();
	local name = ValidName(self.editBox:GetText());
	if ( not name ) then
		Print("Pick a name that isn't Classic, Modern or already used.");
		return true;
	end
	db.layouts[name] = db.layouts[old];
	db.layouts[old] = nil;
	-- every character on the old name follows it
	for character, layout in pairs(db.active) do
		if ( layout == old ) then
			db.active[character] = name;
		end
	end
	Manager.Refresh();
end

StaticPopupDialogs["CENTURION_EDITMODE_RENAME_LAYOUT"] = {
	text = "Rename layout \"%s\" to:",
	button1 = ACCEPT,
	button2 = CANCEL,
	hasEditBox = 1,
	maxLetters = 32,
	OnAccept = RenameAccept,
	EditBoxOnEnterPressed = function(self)
		local parent = self:GetParent();
		if ( not RenameAccept(parent) ) then
			parent:Hide();
		end
	end,
	EditBoxOnEscapePressed = function(self) self:GetParent():Hide(); end,
	OnShow = function(self) self.editBox:SetText(ActiveName()); self.editBox:SetFocus(); self.editBox:HighlightText(); end,
	timeout = 0,
	whileDead = 1,
	hideOnEscape = 1,
};

StaticPopupDialogs["CENTURION_EDITMODE_DELETE_LAYOUT"] = {
	text = "Delete layout \"%s\"? Characters using it go back to Classic.",
	button1 = DELETE,
	button2 = CANCEL,
	OnAccept = function(self, name)
		db.layouts[name] = nil;
		for character, layout in pairs(db.active) do
			if ( layout == name ) then
				db.active[character] = nil;
			end
		end
		Select(nil);
		LoadWorking();
		ApplyAll();
		EditMode_RefreshOverlays();
		Manager.Refresh();
	end,
	timeout = 0,
	whileDead = 1,
	hideOnEscape = 1,
	showAlert = 1,
};

-- ====================================================================
-- Escape menu button, slash command, events
-- ====================================================================

local menuButton = CreateFrame("Button", "GameMenuButtonEditMode", GameMenuFrame, "GameMenuButtonTemplate");
menuButton:SetText("Edit Mode");
menuButton:SetPoint("TOP", GameMenuButtonUIOptions, "BOTTOM", 0, -1);
GameMenuButtonKeybindings:SetPoint("TOP", menuButton, "BOTTOM", 0, -1);
GameMenuFrame:SetHeight(GameMenuFrame:GetHeight() + 21);
menuButton:SetScript("OnClick", function()
	PlaySound("igMainMenuOption");
	CenturionEditMode_Open();
end);

SLASH_CENTURIONEDITMODE1 = "/editmode";
SlashCmdList["CENTURIONEDITMODE"] = function()
	if ( editing ) then
		Manager:Hide();
	else
		CenturionEditMode_Open();
	end
end;

local events = CreateFrame("Frame");
events:RegisterEvent("PLAYER_LOGIN");
events:RegisterEvent("PLAYER_REGEN_DISABLED");
events:RegisterEvent("PLAYER_REGEN_ENABLED");
events:RegisterEvent("DISPLAY_SIZE_CHANGED");
events:RegisterEvent("UI_SCALE_CHANGED");
events:SetScript("OnEvent", function(self, event)
	if ( event == "PLAYER_LOGIN" ) then
		if ( type(CENTURION_EDIT_MODE) ~= "table" ) then
			CENTURION_EDIT_MODE = {};
		end
		db = CENTURION_EDIT_MODE;
		db.version = 1;
		db.layouts = db.layouts or {};
		db.active = db.active or {};
		MovePresetNamedLayouts();
		if ( db.showGrid == nil ) then db.showGrid = true; end
		if ( db.snap == nil ) then db.snap = true; end
		db.gridSpacing = db.gridSpacing or 40;
		RegisterBuiltins();
		LoadWorking();
		ApplyAll();
	elseif ( event == "PLAYER_REGEN_DISABLED" ) then
		-- protected frames freeze in combat: leave edit mode, keep the changes
		if ( editing ) then
			StaticPopup_Hide("CENTURION_EDITMODE_UNSAVED");
			editing = false;
			Manager:Hide();
			Close();
			if ( dirty ) then
				Print("closed for combat. Your changes are kept until you save or revert them.");
			end
		end
	elseif ( event == "PLAYER_REGEN_ENABLED" ) then
		if ( pendingApply and db ) then
			ApplyAll();
		end
	else
		if ( editing ) then
			UpdateGrid();
			EditMode_RefreshOverlays();
		end
	end
end);

-- ====================================================================
-- for addons: CenturionEditMode_RegisterSystem{ key = "MyAddonFrame",
-- name = "My Frame", frame = MyFrame, settings = { CenturionEditMode_SIZE } }
-- after PLAYER_LOGIN. Saved positions apply as soon as it is registered.
-- ====================================================================

CenturionEditMode_SIZE = SIZE;

function CenturionEditMode_RegisterSystem(def)
	local sys = RegisterSystem(def);
	if ( db and not Blocked(sys) ) then
		ApplySystem(sys);
	end
	return sys;
end
