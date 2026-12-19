-- CenturionGamePadHUD.lua - the controller's action bars (FrameXML, patch-enUS-A).
--
-- Four clusters, one per layer of the client-tweaks gamepad (gamepad.cpp):
-- the buttons on their own (top centre), with LT held (left), with RT held
-- (right) and with both held (bottom). Each cluster is the D-pad (square
-- slots, left) and the face buttons (round slots, right), laid out the way
-- they sit on the controller, plus LB / RB above the outer corners.
--
-- The slots only show; the DLL presses the bindings itself (RunBinding). A
-- slot bound to an action button (ACTIONBUTTONn, MULTIACTIONBARmBUTTONn)
-- shows that button's action: icon, cooldown, count, usable / range tint. Any
-- other command shows an icon for it. The mapping is the gamepadBindings CVar
-- the Gamepad Buttons page edits ("A=JUMP;LT+X=ACTIONBUTTON9;...").
--
-- The DLL tells this file the controller's state only when it changes:
-- CenturionGamePadHUD_SetState(state), -1 = no controller, else the layer
-- held (0 none, 1 LT, 2 RT, 3 both), and the same value into the CVar
-- gamepadState, which outlives a UI reload, so a fresh UI reads it once at
-- load. (A once-a-second heartbeat before this made the HUD blink whenever
-- a beat came late.) It calls CenturionGamePadHUD_Press(key, down) for each
-- press. Nothing in the HUD
-- is protected, so it shows, hides and updates in combat as well.
--
-- Menus: while a window is open (see OpenMenus) this file sets the CVar
-- gamepadMenu to 1, and the DLL then sends the D-pad, A, B and X here
-- (CenturionGamePadMenu_Press) instead of to their bindings: the D-pad
-- moves a highlight between the window's buttons, A clicks, X right-clicks,
-- B closes.

local HUD = CreateFrame("Frame", "CenturionGamePadHUD", UIParent);
HUD:SetFrameStrata("MEDIUM");
HUD:SetWidth(800);
HUD:SetHeight(300);
HUD:SetPoint("BOTTOM", UIParent, "BOTTOM", 0, 58);
HUD:EnableMouse(false);
HUD:Hide();

local SIZE, SHOULDER = 34, 24;
local DX, DY = 38, 21;                 -- a diamond: up / down at +-DY, left / right at +-DX
local HALF = 66;                       -- each diamond's centre from the cluster's

-- the layers, as gamepad.cpp numbers them (LT = 1, RT = 2)
local LAYERS = {
	[0] = { prefix = "",       x = 0,    y = 215 },
	[1] = { prefix = "LT+",    x = -275, y = 130, badge = "LT" },
	[2] = { prefix = "RT+",    x = 275,  y = 130, badge = "RT" },
	[3] = { prefix = "LT+RT+", x = 0,    y = 45,  badge = "LT + RT" },
};

-- slot positions inside a cluster
local SLOTS = {
	{ button = "DPADUP",    x = -HALF,       y = DY,  round = false },
	{ button = "DPADLEFT",  x = -HALF - DX,  y = 0,   round = false },
	{ button = "DPADRIGHT", x = -HALF + DX,  y = 0,   round = false },
	{ button = "DPADDOWN",  x = -HALF,       y = -DY, round = false },
	{ button = "Y",         x = HALF,        y = DY,  round = true },
	{ button = "X",         x = HALF - DX,   y = 0,   round = true },
	{ button = "B",         x = HALF + DX,   y = 0,   round = true },
	{ button = "A",         x = HALF,        y = -DY, round = true },
	{ button = "LB",        x = -HALF - DX,  y = 38,  round = false, small = true },
	{ button = "RB",        x = HALF + DX,   y = 38,  round = true,  small = true },
};

-- the command -> action-button frame of the bars the bindings drive
local BARS = {
	MULTIACTIONBAR1BUTTON = "MultiBarBottomLeftButton",
	MULTIACTIONBAR2BUTTON = "MultiBarBottomRightButton",
	MULTIACTIONBAR3BUTTON = "MultiBarRightButton",
	MULTIACTIONBAR4BUTTON = "MultiBarLeftButton",
};

-- icons for the commands that are not action buttons
local COMMAND_ICONS = {
	JUMP                = "Interface\\Icons\\Spell_Magic_FeatherFall",
	TOGGLEAUTORUN       = "Interface\\Icons\\Ability_Rogue_Sprint",
	TARGETNEARESTENEMY  = "Interface\\Icons\\Ability_Hunter_MarkedForDeath",
	TARGETPREVIOUSENEMY = "Interface\\Icons\\Ability_Hunter_MarkedForDeath",
	TARGETNEARESTFRIEND = "Interface\\Icons\\Spell_Holy_FlashHeal",
	TARGETPREVIOUSFRIEND = "Interface\\Icons\\Spell_Holy_FlashHeal",
	TARGETSELF          = "Interface\\Icons\\Spell_Holy_InnerFire",
	ASSISTTARGET        = "Interface\\Icons\\Ability_Warrior_BattleShout",
	INTERACTTARGET      = "Interface\\Icons\\INV_Gauntlets_04",
	INTERACTMOUSEOVER   = "Interface\\Icons\\INV_Gauntlets_04",
	TOGGLEGAMEMENU      = "Interface\\Icons\\INV_Misc_Gear_01",
	TOGGLEWORLDMAP      = "Interface\\Icons\\INV_Misc_Map_01",
	OPENALLBAGS         = "Interface\\Icons\\INV_Misc_Bag_08",
	TOGGLEBACKPACK      = "Interface\\Icons\\INV_Misc_Bag_08",
	TOGGLESPELLBOOK     = "Interface\\Icons\\INV_Misc_Book_09",
	NEXTACTIONPAGE      = "Interface\\Buttons\\UI-SpellbookIcon-NextPage-Up",
	PREVIOUSACTIONPAGE  = "Interface\\Buttons\\UI-SpellbookIcon-PrevPage-Up",
	CURSOR              = "Interface\\Cursor\\Point",
	CLICK               = "Interface\\Cursor\\Point",
	RIGHTCLICK          = "Interface\\Cursor\\Point",
};
local UNKNOWN_ICON = "Interface\\Icons\\INV_Misc_QuestionMark";

local clusters, slotsByKey, allSlots = {}, {}, {};
local layer = 0;

-- ------------------------------------------------------------ building
local function SetIcon(slot, path)
	if ( slot.path == path ) then
		return;
	end
	slot.path = path;
	local icon = slot.icon;
	if ( not path ) then
		icon:Hide();
		return;
	end
	icon:Show();
	if ( path == "player" ) then
		SetPortraitTexture(icon, "player");
		icon:SetTexCoord(0, 1, 0, 1);
	elseif ( slot.round ) then
		SetPortraitToTexture(icon, path);
	else
		icon:SetTexture(path);
		icon:SetTexCoord(0.07, 0.93, 0.07, 0.93);
	end
end

local function MakeSlot(cluster, def)
	local size = def.small and SHOULDER or SIZE;
	local slot = CreateFrame("Frame", nil, cluster);
	slot:SetWidth(size);
	slot:SetHeight(size);
	slot:SetPoint("CENTER", cluster, "CENTER", def.x, def.y);
	slot:EnableMouse(false);
	slot.round, slot.size = def.round, size;

	slot.bg = slot:CreateTexture(nil, "BACKGROUND");
	slot.bg:SetAllPoints();
	if ( def.round ) then
		SetPortraitToTexture(slot.bg, "Interface\\Tooltips\\UI-Tooltip-Background");
		slot.bg:SetVertexColor(0, 0, 0, 0.6);
	else
		slot.bg:SetTexture("Interface\\Buttons\\UI-Quickslot");
		slot.bg:SetTexCoord(12/64, 51/64, 12/64, 51/64);
		slot.bg:SetVertexColor(1, 1, 1, 0.7);
	end

	slot.icon = slot:CreateTexture(nil, "ARTWORK");
	slot.icon:SetAllPoints();

	slot.cooldown = CreateFrame("Cooldown", nil, slot, "CooldownFrameTemplate");
	local inset = def.round and math.floor(size * 0.15) or 1;
	slot.cooldown:SetPoint("TOPLEFT", inset, -inset);
	slot.cooldown:SetPoint("BOTTOMRIGHT", -inset, inset);

	-- the border sits above the cooldown sweep
	local over = CreateFrame("Frame", nil, slot);
	over:SetAllPoints();
	over:SetFrameLevel(slot.cooldown:GetFrameLevel() + 1);
	slot.border = over:CreateTexture(nil, "OVERLAY");
	slot.border:SetPoint("CENTER");
	if ( def.round ) then
		-- the tracking-button ring: 29 of its 64 px, in the top-left corner
		slot.border:SetTexture("Interface\\Minimap\\MiniMap-TrackingBorder");
		slot.border:SetTexCoord(2/64, 37/64, 2/64, 37/64);
		slot.border:SetWidth(size * 35 / 25);
		slot.border:SetHeight(size * 35 / 25);
	else
		slot.border:SetTexture("Interface\\Buttons\\UI-Quickslot2");
		slot.border:SetWidth(size * 66 / 36);
		slot.border:SetHeight(size * 66 / 36);
	end
	slot.glow = over:CreateTexture(nil, "OVERLAY");
	slot.glow:SetTexture("Interface\\Buttons\\CheckButtonHilight");
	slot.glow:SetBlendMode("ADD");
	slot.glow:SetAllPoints();
	slot.glow:Hide();
	slot.count = over:CreateFontString(nil, "OVERLAY", "NumberFontNormalSmall");
	slot.count:SetPoint("BOTTOMRIGHT", slot, "BOTTOMRIGHT", def.round and -2 or 0, 2);

	slot.button = def.button;
	tinsert(allSlots, slot);
	return slot;
end

for id = 0, 3 do
	local info = LAYERS[id];
	local cluster = CreateFrame("Frame", nil, HUD);
	cluster:SetWidth(2 * (HALF + DX) + SIZE);
	cluster:SetHeight(2 * DY + SIZE + 30);
	cluster:SetPoint("CENTER", HUD, "BOTTOM", info.x, info.y);
	cluster:EnableMouse(false);
	cluster.layer = id;
	for _, def in ipairs(SLOTS) do
		local slot = MakeSlot(cluster, def);
		slot.key = info.prefix..def.button;
		slotsByKey[slot.key] = slot;
	end
	if ( info.badge ) then
		local badge = CreateFrame("Frame", nil, cluster);
		badge:SetPoint("CENTER", cluster, "CENTER", 0, -DY - 12);
		badge:SetHeight(18);
		badge:SetBackdrop({
			bgFile = "Interface\\Tooltips\\UI-Tooltip-Background",
			edgeFile = "Interface\\Tooltips\\UI-Tooltip-Border",
			tile = true, tileSize = 16, edgeSize = 10,
			insets = { left = 2, right = 2, top = 2, bottom = 2 },
		});
		badge:SetBackdropColor(0, 0, 0, 0.8);
		badge:SetBackdropBorderColor(0.6, 0.6, 0.6, 1);
		local text = badge:CreateFontString(nil, "ARTWORK", "GameFontHighlightSmall");
		text:SetPoint("CENTER");
		text:SetText(info.badge);
		badge:SetWidth(text:GetStringWidth() + 14);
	end
	clusters[id] = cluster;
end

-- ------------------------------------------------------------ the mapping
local mapString, mapping = nil, {};

local function ReadMapping()
	local ok, value = pcall(GetCVar, "gamepadBindings");
	if ( not ok or not value or value == mapString ) then
		return;
	end
	mapString = value;
	mapping = {};
	for key, command in string.gmatch(value, "([^;=]+)=([^;]*)") do
		mapping[key] = command;
	end
	for _, slot in ipairs(allSlots) do
		slot.command = mapping[slot.key] or "";
	end
end

-- the action slot behind an action-button command, as its own bar button has it
local function ActionFor(command)
	local bar, index = string.match(command, "^(.-BUTTON)(%d+)$");
	if ( not bar ) then
		return nil;
	end
	index = tonumber(index);
	local button;
	if ( bar == "ACTIONBUTTON" ) then
		if ( BonusActionBarFrame and BonusActionBarFrame:IsShown() ) then
			button = _G["BonusActionButton"..index];
		else
			button = _G["ActionButton"..index];
		end
		if ( button and button.action ) then
			return button.action;
		end
		return index + ((GetActionBarPage() or 1) - 1) * NUM_ACTIONBAR_BUTTONS;
	end
	if ( BARS[bar] ) then
		button = _G[BARS[bar]..index];
		if ( button and button.action ) then
			return button.action;
		end
	end
	return nil;
end

-- ------------------------------------------------------------ updating
local function BorderColor(slot)
	if ( slot.pressed ) then
		slot.border:SetVertexColor(1, 0.85, 0.3);
	elseif ( slot.current and slot.round ) then
		slot.border:SetVertexColor(1, 1, 0.4);
	else
		slot.border:SetVertexColor(1, 1, 1);
	end
end

local function SetCurrent(slot, current)
	current = current and true or false;
	if ( slot.current == current ) then
		return;
	end
	slot.current = current;
	if ( current and not slot.round ) then
		slot.glow:Show();
	else
		slot.glow:Hide();
	end
	BorderColor(slot);
end
local function UpdateSlot(slot)
	local command = slot.command or "";
	local action = command ~= "" and ActionFor(command);
	slot.action = action;
	if ( action ) then
		local texture = GetActionTexture(action);
		SetIcon(slot, texture);
		if ( not texture ) then
			slot.count:SetText("");
			slot.cooldown:Hide();
			SetCurrent(slot, false);
			return;
		end
		if ( IsConsumableAction(action) or IsStackableAction(action) ) then
			slot.count:SetText(GetActionCount(action));
		else
			slot.count:SetText("");
		end
		local start, duration, enable = GetActionCooldown(action);
		if ( start ~= slot.cdStart or duration ~= slot.cdDuration ) then
			slot.cdStart, slot.cdDuration = start, duration;
			CooldownFrame_SetTimer(slot.cooldown, start, duration, enable);
		end
		local usable, noMana = IsUsableAction(action);
		if ( ActionHasRange(action) and IsActionInRange(action) == 0 ) then
			slot.icon:SetVertexColor(0.8, 0.1, 0.1);
		elseif ( usable ) then
			slot.icon:SetVertexColor(1, 1, 1);
		elseif ( noMana ) then
			slot.icon:SetVertexColor(0.5, 0.5, 1);
		else
			slot.icon:SetVertexColor(0.4, 0.4, 0.4);
		end
		SetCurrent(slot, IsCurrentAction(action) or IsAutoRepeatAction(action));
		return;
	end
	slot.count:SetText("");
	SetCurrent(slot, false);
	if ( slot.cdStart ) then
		slot.cdStart, slot.cdDuration = nil, nil;
		slot.cooldown:Hide();
	end
	slot.icon:SetVertexColor(1, 1, 1);
	if ( command == "" ) then
		SetIcon(slot, nil);
	elseif ( command == "TOGGLECHARACTER0" ) then
		SetIcon(slot, "player");
	else
		SetIcon(slot, COMMAND_ICONS[command] or UNKNOWN_ICON);
	end
end

local function UpdateAll()
	ReadMapping();
	for _, slot in ipairs(allSlots) do
		UpdateSlot(slot);
	end
end

local function ShowLayer()
	for id, cluster in pairs(clusters) do
		-- an anchor offset is in the frame's own scale: divide to stay in place
		local scale = id == layer and 1.08 or 1;
		cluster:SetScale(scale);
		cluster:SetPoint("CENTER", HUD, "BOTTOM", LAYERS[id].x / scale, LAYERS[id].y / scale);
		if ( id == layer ) then
			cluster:SetAlpha(1);
		else
			cluster:SetAlpha(layer == 0 and 0.8 or 0.45);
		end
	end
end
ShowLayer();

local elapsedSince = 0;
HUD:SetScript("OnUpdate", function(self, elapsed)
	elapsedSince = elapsedSince + elapsed;
	if ( elapsedSince >= 0.1 ) then
		elapsedSince = 0;
		UpdateAll();
	end
end);
HUD:SetScript("OnShow", UpdateAll);

-- ------------------------------------------------------------ from the DLL
function CenturionGamePadHUD_Press(key, down)
	local slot = slotsByKey[key];
	if ( not slot ) then
		return;
	end
	slot.pressed = down == 1;
	slot.icon:ClearAllPoints();
	if ( slot.pressed ) then
		slot.icon:SetPoint("TOPLEFT", 2, -2);
		slot.icon:SetPoint("BOTTOMRIGHT", -2, 2);
	else
		slot.icon:SetAllPoints();
	end
	BorderColor(slot);
end

-- The stock action bars step aside while the HUD is up: parented to a
-- hidden frame (their key bindings still press them, which is how the
-- controller acts), and put back when it goes. They are protected, so this
-- waits for the end of combat. A frame something else has re-parented in
-- between (the vehicle bar takes BonusActionBarFrame) is left where it is.
local hider = CreateFrame("Frame");
hider:Hide();
local STOCK_BARS = { "MultiBarBottomLeft", "MultiBarBottomRight", "MultiBarRight", "MultiBarLeft", "BonusActionBarFrame" };
for i = 1, 12 do
	tinsert(STOCK_BARS, "ActionButton"..i);
end
local homes = {};          -- frame -> its own parent, while hidden

local function StockBars(hide)
	if ( InCombatLockdown() ) then
		return;
	end
	if ( hide ) then
		for _, name in ipairs(STOCK_BARS) do
			local frame = _G[name];
			if ( frame ) then
				local parent = frame:GetParent();
				if ( not homes[frame] ) then
					homes[frame] = parent;
					frame:SetParent(hider);
				elseif ( parent == homes[frame] ) then   -- put back by its own code
					frame:SetParent(hider);
				end
			end
		end
	else
		for frame, parent in pairs(homes) do
			if ( frame:GetParent() == hider ) then
				frame:SetParent(parent);
			end
			homes[frame] = nil;
		end
	end
end

local function CVarValue(name)
	local ok, value = pcall(GetCVar, name);
	if ( ok ) then
		return value;
	end
	return nil;
end

-- ------------------------------------------------------------ menus with the D-pad
-- the windows that count as a menu: Blizzard's panel slots, the frames
-- Escape closes, the bags, popups and dropdowns, and a few that are none of
-- those
local MENU_FRAMES = {
	"GameMenuFrame", "InterfaceOptionsFrame", "VideoOptionsFrame", "AudioOptionsFrame",
	"KeyBindingFrame", "MacroFrame", "WorldMapFrame", "HelpFrame", "ChatConfigFrame",
	"StaticPopup1", "StaticPopup2", "StaticPopup3", "StaticPopup4",
	"DropDownList1", "DropDownList2", "LootFrame",
};
local PANEL_SLOTS = { "left", "center", "right", "doublewide", "fullscreen" };

local function OpenMenus()
	local list, seen = {}, {};
	local function Add(frame)
		if ( frame and not seen[frame] and frame.IsVisible and frame:IsVisible() ) then
			seen[frame] = true;
			tinsert(list, frame);
		end
	end
	for _, name in ipairs(MENU_FRAMES) do
		Add(_G[name]);
	end
	if ( GetUIPanel ) then
		for _, slot in ipairs(PANEL_SLOTS) do
			local ok, frame = pcall(GetUIPanel, slot);
			if ( ok ) then
				Add(frame);
			end
		end
	end
	if ( UISpecialFrames ) then
		for _, name in ipairs(UISpecialFrames) do
			Add(_G[name]);
		end
	end
	for i = 1, (NUM_CONTAINER_FRAMES or 13) do
		Add(_G["ContainerFrame"..i]);
	end
	return list;
end

-- what can be selected inside them: shown, mouse-enabled buttons, check
-- buttons and sliders, big enough to aim at, on the screen
local NAV_TYPES = { Button = true, CheckButton = true, Slider = true };

local function Center(frame)
	local x, y = frame:GetCenter();
	if ( not x ) then
		return nil;
	end
	local scale = frame:GetEffectiveScale();
	return x * scale, y * scale;
end

local function Collect(frame, out, depth)
	if ( depth > 10 ) then
		return;
	end
	local children = { frame:GetChildren() };
	for _, child in ipairs(children) do
		if ( child:IsVisible() ) then
			if ( NAV_TYPES[child:GetObjectType()] and child:IsMouseEnabled()
					and (child:GetObjectType() == "Slider" or child:IsEnabled()) ) then
				local w, h = child:GetWidth(), child:GetHeight();
				local x, y = Center(child);
				if ( x and w >= 6 and h >= 6 ) then
					local sw = UIParent:GetWidth() * UIParent:GetEffectiveScale();
					local sh = UIParent:GetHeight() * UIParent:GetEffectiveScale();
					if ( x >= 0 and y >= 0 and x <= sw and y <= sh ) then
						tinsert(out, child);
					end
				end
			end
			Collect(child, out, depth + 1);
		end
	end
end

local function Navigable()
	local out = {};
	for _, frame in ipairs(OpenMenus()) do
		Collect(frame, out, 0);
	end
	return out;
end

local cursor = CreateFrame("Frame", "CenturionGamePadMenuCursor", UIParent);
cursor:SetFrameStrata("TOOLTIP");
cursor:SetBackdrop({ edgeFile = "Interface\\Tooltips\\UI-Tooltip-Border", edgeSize = 14,
	insets = { left = 3, right = 3, top = 3, bottom = 3 } });
cursor:SetBackdropBorderColor(1, 0.82, 0, 1);
cursor:EnableMouse(false);
cursor:Hide();
local current;

local function Leave()
	if ( current ) then
		local leave = current:GetScript("OnLeave");
		if ( leave ) then
			pcall(leave, current);
		end
	end
	current = nil;
	cursor:Hide();
end

local function Select(frame)
	if ( frame == current ) then
		return;
	end
	Leave();
	if ( not frame ) then
		return;
	end
	current = frame;
	cursor:ClearAllPoints();
	cursor:SetPoint("TOPLEFT", frame, "TOPLEFT", -5, 5);
	cursor:SetPoint("BOTTOMRIGHT", frame, "BOTTOMRIGHT", 5, -5);
	cursor:Show();
	local enter = frame:GetScript("OnEnter");
	if ( enter ) then
		pcall(enter, frame);
	end
end

-- the first thing to select: top-most, then left-most
local function First(items)
	local best, bx, by;
	for _, item in ipairs(items) do
		local x, y = Center(item);
		if ( not best or y > by + 4 or (math.abs(y - by) <= 4 and x < bx) ) then
			best, bx, by = item, x, y;
		end
	end
	return best;
end

local DIRECTIONS = { DPADUP = { 0, 1 }, DPADDOWN = { 0, -1 }, DPADLEFT = { -1, 0 }, DPADRIGHT = { 1, 0 } };

local function Move(button)
	local items = Navigable();
	local valid = false;
	for _, item in ipairs(items) do
		if ( item == current ) then
			valid = true;
			break;
		end
	end
	if ( not valid ) then
		Select(First(items));
		return;
	end
	local dir = DIRECTIONS[button];
	-- a slider takes left / right itself
	if ( current:GetObjectType() == "Slider" and dir[1] ~= 0 ) then
		local lo, hi = current:GetMinMaxValues();
		local step = current:GetValueStep();
		if ( not step or step <= 0 ) then
			step = (hi - lo) / 20;
		end
		local value = current:GetValue() + dir[1] * step;
		if ( value < lo ) then value = lo; elseif ( value > hi ) then value = hi; end
		current:SetValue(value);
		return;
	end
	local cx, cy = Center(current);
	local best, bestScore;
	for _, item in ipairs(items) do
		if ( item ~= current ) then
			local x, y = Center(item);
			local dx, dy = x - cx, y - cy;
			local along = dx * dir[1] + dy * dir[2];             -- how far that way
			local across = math.abs(dx * dir[2]) + math.abs(dy * dir[1]);
			if ( along > 2 ) then
				local score = along + across * 2.5;
				if ( not bestScore or score < bestScore ) then
					best, bestScore = item, score;
				end
			end
		end
	end
	if ( best ) then
		Select(best);
	end
end

local function Close()
	if ( DropDownList1 and DropDownList1:IsVisible() ) then
		CloseDropDownMenus();
	else
		ToggleGameMenu();
	end
	Leave();
end

function CenturionGamePadMenu_Press(button)
	if ( DIRECTIONS[button] ) then
		Move(button);
	elseif ( button == "A" or button == "X" ) then
		if ( current and current:IsVisible() and current:GetObjectType() ~= "Slider" ) then
			current:Click(button == "A" and "LeftButton" or "RightButton");
		else
			Move("DPADDOWN");
		end
	elseif ( button == "B" ) then
		Close();
	end
end

local menuSent;
local function UpdateMenu(connected)
	local open = connected and #OpenMenus() > 0;
	local value = open and "1" or "0";
	if ( value ~= menuSent ) then
		menuSent = value;
		pcall(SetCVar, "gamepadMenu", value);
	end
	if ( not open ) then
		if ( current or cursor:IsShown() ) then
			Leave();
		end
	elseif ( not current or not current:IsVisible() ) then
		Select(First(Navigable()));
	end
end

-- the controller's state, as the DLL last told it
local padState = -1;

local function ApplyState()
	local connected = padState >= 0;
	local want = connected and CVarValue("gamepadHUD") ~= "0";
	if ( want ) then
		if ( padState ~= layer and clusters[padState] ) then
			layer = padState;
			ShowLayer();
		end
		if ( not HUD:IsShown() ) then
			HUD:Show();
		end
	elseif ( HUD:IsShown() ) then
		HUD:Hide();
	end
	return connected, want;
end

function CenturionGamePadHUD_SetState(state)
	padState = tonumber(state) or -1;
	ApplyState();
end

-- once at load (and after a UI reload): the value the DLL set last
local loader = CreateFrame("Frame");
loader:RegisterEvent("PLAYER_LOGIN");
loader:SetScript("OnEvent", function()
	CenturionGamePadHUD_SetState(CVarValue("gamepadState"));
end);

-- The rest has no event to wait for: the HUD option and size (set on the
-- options page), whether a window is open, and the stock bars, which other
-- code may put back. A light look every 0.15 s; nothing is sent anywhere
-- unless it changed.
local driver = CreateFrame("Frame");
local slowElapsed = 0;
driver:SetScript("OnUpdate", function(self, elapsed)
	slowElapsed = slowElapsed + elapsed;
	if ( slowElapsed < 0.15 ) then
		return;
	end
	slowElapsed = 0;
	local connected, want = ApplyState();
	if ( want ) then
		local scale = tonumber(CVarValue("gamepadHUDScale") or "") or 1;
		if ( scale < 0.5 ) then scale = 0.5; elseif ( scale > 1.5 ) then scale = 1.5; end
		if ( math.abs(HUD:GetScale() - scale) > 0.001 ) then
			HUD:SetScale(scale);
		end
	end
	StockBars(want and true or false);
	UpdateMenu(connected);
end);
