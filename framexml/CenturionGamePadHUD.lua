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
-- The DLL calls CenturionGamePadHUD_State(layer) about once a second while a
-- controller is connected (and at once when LT / RT change the layer), and
-- CenturionGamePadHUD_Press(key, down) for each press. No call for a few
-- seconds = no controller, and the HUD hides. Nothing here is protected, so
-- it shows, hides and updates in combat as well.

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
local lastBeat = nil;

function CenturionGamePadHUD_State(newLayer)
	lastBeat = GetTime();
	newLayer = tonumber(newLayer) or 0;
	if ( newLayer ~= layer and clusters[newLayer] ) then
		layer = newLayer;
		ShowLayer();
	end
end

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

-- shown while the DLL reports a controller and the option is on
local driver = CreateFrame("Frame");
local driverElapsed = 0;
driver:SetScript("OnUpdate", function(self, elapsed)
	driverElapsed = driverElapsed + elapsed;
	if ( driverElapsed < 0.25 ) then
		return;
	end
	driverElapsed = 0;
	local want = lastBeat and (GetTime() - lastBeat) < 3.5;
	if ( want ) then
		local ok, value = pcall(GetCVar, "gamepadHUD");
		want = not ok or value ~= "0";
		local okScale, scale = pcall(GetCVar, "gamepadHUDScale");
		scale = okScale and tonumber(scale or "") or 1;
		if ( scale < 0.5 ) then scale = 0.5; elseif ( scale > 1.5 ) then scale = 1.5; end
		if ( math.abs(HUD:GetScale() - scale) > 0.001 ) then
			HUD:SetScale(scale);
		end
	end
	if ( want and not HUD:IsShown() ) then
		HUD:Show();
	elseif ( not want and HUD:IsShown() ) then
		HUD:Hide();
	end
	StockBars(want and true or false);
end);
