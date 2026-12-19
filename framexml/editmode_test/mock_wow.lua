-- A small stand-in for the 3.3.5 frame API, enough to load and drive
-- CenturionEditMode.lua outside the game: anchors resolve to real rects
-- (one or two points per axis), scales multiply down the parent chain,
-- events and scripts fire, popups and drop-down menus are recorded.
-- Runs on Lua 5.3 (run_lua.py), so the 5.1 globals are put back first.

unpack = table.unpack
floor, ceil, min, max, abs = math.floor, math.ceil, math.min, math.max, math.abs
tinsert, tremove, sort = table.insert, table.remove, table.sort
strsub, strlower, gmatch = string.sub, string.lower, string.gmatch
function strtrim(s) return (s:gsub("^%s+", ""):gsub("%s+$", "")) end
function wipe(t) for k in pairs(t) do t[k] = nil end return t end
-- 5.1's %d takes 40.0; 5.3's does not
local realFormat = string.format
function format(fmt, ...)
	local args = { ... }
	for i, v in ipairs(args) do
		if type(v) == "number" and math.type(v) == "float" and v == floor(v) then
			args[i] = math.tointeger(v)
		end
	end
	return realFormat(fmt, unpack(args))
end
string.format = format

SCREEN_W, SCREEN_H = 1920, 1080
MOCK = { combat = false, cursorX = 0, cursorY = 0, popups = {}, drivers = {}, errors = {} }

local frames = {}
local Region = {}
local RegionMT = { __index = Region }

local function resolve(rel)
	if type(rel) == "string" then
		return _G[rel]
	end
	return rel
end

local H = { TOPLEFT = 0, LEFT = 0, BOTTOMLEFT = 0, TOP = 0.5, CENTER = 0.5, BOTTOM = 0.5, TOPRIGHT = 1, RIGHT = 1, BOTTOMRIGHT = 1 }
local V = { TOPLEFT = 1, TOP = 1, TOPRIGHT = 1, LEFT = 0.5, CENTER = 0.5, RIGHT = 0.5, BOTTOMLEFT = 0, BOTTOM = 0, BOTTOMRIGHT = 0 }

local function new(kind, name, parent)
	local r = setmetatable({ kind = kind, name = name, parent = parent, points = {}, w = 0, h = 0,
		scale = 1, shown = true, alpha = 1, scripts = {}, children = {}, attributes = {} }, RegionMT)
	if parent then tinsert(parent.children, r) end
	if name then _G[name] = r end
	tinsert(frames, r)
	return r
end

function Region:GetName() return self.name end
function Region:GetParent() return self.parent end
function Region:SetParent(p)
	if self.parent then
		for i, c in ipairs(self.parent.children) do if c == self then tremove(self.parent.children, i) break end end
	end
	self.parent = resolve(p)
	if self.parent then tinsert(self.parent.children, self) end
end
function Region:SetScale(s) assert(type(s) == "number" and s > 0, "bad scale") self.scale = s end
function Region:GetScale() return self.scale end
function Region:GetEffectiveScale()
	local s = self.scale
	local p = self.parent
	while p do s = s * p.scale p = p.parent end
	return s
end
function Region:SetWidth(w) assert(type(w) == "number", "SetWidth needs a number") self.w = w end
function Region:SetHeight(h) assert(type(h) == "number", "SetHeight needs a number") self.h = h end
function Region:SetSize(w, h) self.w, self.h = w, h end
function Region:SetAlpha(a) self.alpha = a end
function Region:GetAlpha() return self.alpha end
function Region:ClearAllPoints() self.points = {} end
function Region:SetPoint(point, a, b, c, d)
	assert(H[point], "bad point " .. tostring(point))
	local rel, relPoint, x, y
	if type(a) == "number" then
		rel, relPoint, x, y = nil, point, a, b
	else
		rel, relPoint, x, y = a, b, c, d
	end
	rel = resolve(rel) or self.parent
	relPoint = relPoint or point
	for i, p in ipairs(self.points) do
		if p[1] == point then tremove(self.points, i) break end
	end
	assert(rel ~= self, "anchored to itself")
	tinsert(self.points, { point, rel, relPoint, x or 0, y or 0 })
end
function Region:SetAllPoints(rel)
	rel = resolve(rel) or self.parent
	self:ClearAllPoints()
	self:SetPoint("TOPLEFT", rel, "TOPLEFT", 0, 0)
	self:SetPoint("BOTTOMRIGHT", rel, "BOTTOMRIGHT", 0, 0)
end
function Region:GetNumPoints() return #self.points end
function Region:GetPoint(i)
	local p = self.points[i or 1]
	if not p then return nil end
	return p[1], p[2], p[3], p[4], p[5]
end

-- screen rect: left, bottom, right, top in screen pixels
local depth = 0
function Region:ScreenRect()
	if self == UIParent then return 0, 0, SCREEN_W, SCREEN_H end
	depth = depth + 1
	assert(depth < 60, "anchor loop at " .. tostring(self.name))
	local eff = self:GetEffectiveScale()
	local xs, ys = {}, {}
	for _, p in ipairs(self.points) do
		local l, b, r, t = p[2]:ScreenRect()
		if not l then depth = depth - 1 return nil end
		local ax = l + (r - l) * H[p[3]] + p[4] * eff
		local ay = b + (t - b) * V[p[3]] + p[5] * eff
		tinsert(xs, { H[p[1]], ax })
		tinsert(ys, { V[p[1]], ay })
	end
	depth = depth - 1
	if #xs == 0 then return nil end
	local function axis(list, size)
		if #list >= 2 and list[1][1] ~= list[2][1] then
			local a, b = list[1], list[2]
			local span = (b[2] - a[2]) / (b[1] - a[1])
			local lo = a[2] - a[1] * span
			return lo, lo + span
		end
		local f, v = list[1][1], list[1][2]
		local lo = v - f * size
		return lo, lo + size
	end
	local l, r = axis(xs, self.w * eff)
	local b, t = axis(ys, self.h * eff)
	return l, b, r, t
end
function Region:GetRect()
	local l, b, r, t = self:ScreenRect()
	if not l then return nil end
	local eff = self:GetEffectiveScale()
	return l / eff, b / eff, (r - l) / eff, (t - b) / eff
end
function Region:GetLeft() local l = self:GetRect() return l end
function Region:GetBottom() local _, b = self:GetRect() return b end
function Region:GetTop() local _, b, _, h = self:GetRect() return b and b + h end
function Region:GetRight() local l, _, w = self:GetRect() return l and l + w end
function Region:GetWidth()
	local l, _, w = self:GetRect()
	if l and #self.points >= 2 then return w end
	return self.w
end
function Region:GetHeight()
	local l, _, _, h = self:GetRect()
	if l and #self.points >= 2 then return h end
	return self.h
end
function Region:Show()
	if not self.shown then
		self.shown = true
		if self.scripts.OnShow then self.scripts.OnShow(self) end
	end
end
function Region:Hide()
	if self.shown then
		self.shown = false
		if self.scripts.OnHide then self.scripts.OnHide(self) end
	end
end
function Region:IsShown() return self.shown end
function Region:IsVisible()
	local f = self
	while f do if not f.shown then return false end f = f.parent end
	return true
end
function Region:SetScript(name, fn) self.scripts[name] = fn end
function Region:GetScript(name) return self.scripts[name] end
function Region:HookScript(name, fn)
	local old = self.scripts[name]
	self.scripts[name] = function(...) if old then old(...) end fn(...) end
end
function Region:RegisterEvent(e) self.events = self.events or {} self.events[e] = true end
function Region:UnregisterEvent(e) if self.events then self.events[e] = nil end end
function Region:UnregisterAllEvents() self.events = nil end
function Region:EnableMouse(on) self.mouse = on and true or false end
function Region:IsMouseEnabled() return self.mouse end
function Region:SetAttribute(k, v) self.attributes[k] = v end
function Region:GetAttribute(k) return self.attributes[k] end
function Region:IsProtected() return false end
function Region:SetText(t) self.text = t end
function Region:GetText() return self.text end
function Region:SetChecked(c) self.checked = c and 1 or nil end
function Region:GetChecked() return self.checked end
function Region:Enable() self.enabled = true end
function Region:Disable() self.enabled = false end
function Region:IsEnabled() return self.enabled ~= false end
function Region:SetMinMaxValues(lo, hi) self.lo, self.hi = lo, hi end
function Region:SetValueStep(s) self.step = s end
function Region:SetValue(v)
	self.value = v
	if self.scripts.OnValueChanged then self.scripts.OnValueChanged(self, v) end
end
function Region:GetValue() return self.value end
function Region:GetFontString()
	self.fontString = self.fontString or new("FontString", nil, self)
	return self.fontString
end
function Region:CreateTexture(name) return new("Texture", name, self) end
function Region:CreateFontString(name) return new("FontString", name, self) end
function Region:StartMoving() end
function Region:StopMovingOrSizing() end
function Region:SetFocus() end
function Region:HighlightText() end
local noop = function() end
for _, m in ipairs({ "SetBackdrop", "SetFrameStrata", "SetFrameLevel", "SetToplevel", "SetMovable",
		"SetClampedToScreen", "RegisterForDrag", "RegisterForClicks", "SetTexture", "SetTexCoord",
		"SetFontObject", "SetJustifyH", "SetJustifyV", "SetSpacing", "SetVertexColor", "SetUserPlaced",
		"SetDrawLayer" }) do
	Region[m] = noop
end
function Region:GetFrameLevel() return 1 end

local templates = {
	OptionsSliderTemplate = function(f)
		new("FontString", f.name .. "Low", f) new("FontString", f.name .. "High", f) new("FontString", f.name .. "Text", f)
		f.w, f.h = 144, 17
	end,
	OptionsCheckButtonTemplate = function(f) new("FontString", f.name .. "Text", f) f.w, f.h = 26, 26 end,
	InterfaceOptionsCheckButtonTemplate = function(f) new("FontString", f.name .. "Text", f) f.w, f.h = 26, 26 end,
	UIPanelButtonTemplate = function(f) f.w, f.h = 80, 22 end,
	GameMenuButtonTemplate = function(f) f.w, f.h = 144, 21 end,
	UIPanelCloseButton = function(f) f.w, f.h = 32, 32 end,
	UIDropDownMenuTemplate = function(f) f.w, f.h = 160, 32 end,
}

function CreateFrame(kind, name, parent, template)
	parent = resolve(parent)
	local f = new(kind, name, parent)
	if template then
		assert(templates[template], "no mock for template " .. template)
		templates[template](f)
	end
	if template == "UIPanelCloseButton" then
		f:SetScript("OnClick", function(self) self:GetParent():Hide() end)
	end
	return f
end

UIParent = new("Frame", "UIParent", nil)
UIParent.w, UIParent.h = SCREEN_W, SCREEN_H

function FireEvent(event, ...)
	for _, f in ipairs(frames) do
		if f.events and f.events[event] and f.scripts.OnEvent then
			f.scripts.OnEvent(f, event, ...)
		end
	end
end

function AllFrames() return frames end

-- hooks ---------------------------------------------------------------------
function hooksecurefunc(a, b, c)
	local tbl, key, fn = _G, a, b
	if type(a) == "table" then tbl, key, fn = a, b, c end
	local old = tbl[key]
	assert(old, "hooksecurefunc: no " .. tostring(key))
	tbl[key] = function(...)
		local r = { old(...) }
		fn(...)
		return unpack(r)
	end
end

-- api -------------------------------------------------------------------------
function InCombatLockdown() return MOCK.combat end
function GetCursorPosition() return MOCK.cursorX, MOCK.cursorY end
function UnitName() return "Tester" end
function GetRealmName() return "Centurion" end
function UnitClass() return "Rogue", "ROGUE" end
function UnitHasVehicleUI() return false end
function GetNumShapeshiftForms() return 3 end
function IsShiftKeyDown() return false end
function PlaySound() end
function RegisterForSave() end
function RegisterStateDriver(f, kind, driver) MOCK.drivers[f] = driver end
function UnregisterStateDriver(f) MOCK.drivers[f] = nil end
function BlizzardOptionsPanel_Slider_Enable(s) s.enabled = true end
function BlizzardOptionsPanel_Slider_Disable(s) s.enabled = false end
function BlizzardOptionsPanel_CheckButton_Enable(c) c.enabled = true end
function BlizzardOptionsPanel_CheckButton_Disable(c) c.enabled = false end
function UIDropDownMenu_SetWidth() end
function UIDropDownMenu_SetText(f, t) f.menuText = t end
function UIDropDownMenu_EnableDropDown(f) f.enabled = true end
function UIDropDownMenu_DisableDropDown(f) f.enabled = false end
function UIDropDownMenu_CreateInfo() return {} end
function UIDropDownMenu_Initialize(f, init)
	f.menu = {}
	MOCK.currentMenu = f
	init(f, 1)
	MOCK.currentMenu = nil
end
function UIDropDownMenu_AddButton(info)
	tinsert(MOCK.currentMenu.menu, info)
end
function CloseDropDownMenus() end
function HideUIPanel(f) f:Hide() end
function ShowUIPanel(f) f:Show() end
SAVE, ACCEPT, CANCEL, DELETE = "Save", "Accept", "Cancel", "Delete"
StaticPopupDialogs = {}
function StaticPopup_Show(which, a1, a2, data)
	local info = assert(StaticPopupDialogs[which], "no popup " .. which)
	local dialog = { which = which, info = info, data = data, text1 = a1 }
	dialog.editBox = { text = "", SetText = function(self, t) self.text = t end, GetText = function(self) return self.text end,
		SetFocus = noop, HighlightText = noop, GetParent = function() return dialog end }
	dialog.Hide = function() MOCK.popups[which] = nil end
	if info.OnShow then info.OnShow(dialog) end
	MOCK.popups[which] = dialog
	return dialog
end
function StaticPopup_Hide(which) MOCK.popups[which] = nil end
-- press a popup button: 1 = accept, 2 = cancel
function PressPopup(which, button, text)
	local dialog = assert(MOCK.popups[which], "popup not shown: " .. which)
	if text then dialog.editBox.text = text end
	local keep
	if button == 1 then
		keep = dialog.info.OnAccept and dialog.info.OnAccept(dialog, dialog.data)
	else
		keep = dialog.info.OnCancel and dialog.info.OnCancel(dialog, dialog.data, "clicked")
	end
	if not keep and MOCK.popups[which] == dialog then MOCK.popups[which] = nil end
end
UIErrorsFrame = { AddMessage = function(self, m) tinsert(MOCK.errors, m) end }
DEFAULT_CHAT_FRAME = { AddMessage = function(self, m) MOCK.lastChat = m end }
UISpecialFrames = {}
SlashCmdList = {}
SHOW_MULTI_ACTIONBAR_1, SHOW_MULTI_ACTIONBAR_2, SHOW_MULTI_ACTIONBAR_3 = "1", "1", "1"
BUFFS_PER_ROW = 8
function InterfaceOptions_UpdateMultiActionBars() MultiActionBar_Update() end
function FCF_DockUpdate() end
MOCK.manageCalls = 0
FramePositionDelegate = {}
function FramePositionDelegate:UIParentManageFramePositions()
	MOCK.manageCalls = MOCK.manageCalls + 1
	-- the stock manager moves these unless told not to
	if not CastingBarFrame.ignoreFramePositionManager then
		CastingBarFrame:SetPoint("BOTTOM", UIParent, "BOTTOM", 0, 115)
	end
	WatchFrame:ClearAllPoints()
	WatchFrame:SetPoint("TOPRIGHT", MinimapCluster, "BOTTOMRIGHT", 0, 20)
	WatchFrame:SetPoint("BOTTOMRIGHT", UIParent, "BOTTOMRIGHT", 0, 100)
end
function UIParent_ManageFramePositions() FramePositionDelegate:UIParentManageFramePositions() end
function MainMenuBar_AnimFinished() end
function MainMenuBar_UnlockAB() end
function VehicleMenuBar_MoveMicroButtons() end
function MultiActionBar_Update() end
function ShapeshiftBar_Update()
	ShapeshiftButton1:ClearAllPoints()
	ShapeshiftButton1:SetPoint("BOTTOMLEFT", ShapeshiftBarFrame, "BOTTOMLEFT", 12, 3)
end

-- the stock HUD -------------------------------------------------------------
local function F(name, parent, w, h, ...)
	local f = CreateFrame("Frame", name, parent or UIParent)
	f.w, f.h = w, h
	if select("#", ...) > 0 then f:SetPoint(...) end
	return f
end
local function T(name, parent) local t = parent:CreateTexture(name) t.w, t.h = 10, 10 t:SetPoint("CENTER") return t end
local function Row(prefix, parent, count, size, gap, ...)
	local first = F(prefix .. 1, parent, size, size, ...)
	for i = 2, count do
		F(prefix .. i, parent, size, size, "LEFT", prefix .. (i - 1), "RIGHT", gap, 0)
	end
	return first
end
local function Column(prefix, parent, count, size, gap, ...)
	F(prefix .. 1, parent, size, size, ...)
	for i = 2, count do
		F(prefix .. i, parent, size, size, "TOP", prefix .. (i - 1), "BOTTOM", 0, -gap)
	end
end

F("MainMenuBar", UIParent, 1024, 53, "BOTTOM", UIParent, "BOTTOM", 0, 0)
F("MainMenuBarArtFrame", MainMenuBar, 1024, 53, "BOTTOMLEFT", MainMenuBar, "BOTTOMLEFT", 0, 0)
F("MainMenuExpBar", MainMenuBar, 1024, 13, "TOP", MainMenuBar, "TOP", 0, 0)
for i = 0, 3 do T("MainMenuBarTexture" .. i, MainMenuBarArtFrame) end
for _, n in ipairs({ "MainMenuBarLeftEndCap", "MainMenuBarRightEndCap", "MainMenuBarPageNumber" }) do T(n, MainMenuBarArtFrame) end
F("ActionBarUpButton", MainMenuBarArtFrame, 32, 32, "CENTER")
F("ActionBarDownButton", MainMenuBarArtFrame, 32, 32, "CENTER")
Row("ActionButton", MainMenuBarArtFrame, 12, 36, 6, "BOTTOMLEFT", MainMenuBarArtFrame, "BOTTOMLEFT", 8, 4)
F("BonusActionBarFrame", MainMenuBar, 783, 43, "TOPLEFT", MainMenuBar, "BOTTOMLEFT", 4, 43)
T("BonusActionBarTexture0", BonusActionBarFrame) T("BonusActionBarTexture1", BonusActionBarFrame)
Row("BonusActionButton", BonusActionBarFrame, 12, 36, 6, "BOTTOMLEFT", BonusActionBarFrame, "BOTTOMLEFT", 4, 4)
local micro = { "CharacterMicroButton", "SpellbookMicroButton", "TalentMicroButton", "AchievementMicroButton",
	"QuestLogMicroButton", "SocialsMicroButton", "PVPMicroButton", "LFDMicroButton", "MainMenuMicroButton", "HelpMicroButton" }
F(micro[1], MainMenuBarArtFrame, 28, 58, "BOTTOMLEFT", MainMenuBarArtFrame, "BOTTOMLEFT", 552, 2)
for i = 2, #micro do F(micro[i], MainMenuBarArtFrame, 28, 58, "BOTTOMLEFT", micro[i - 1], "BOTTOMRIGHT", -3, 0) end
F("MainMenuBarBackpackButton", MainMenuBarArtFrame, 37, 37, "BOTTOMRIGHT", MainMenuBarArtFrame, "BOTTOMRIGHT", -6, 2)
F("CharacterBag0Slot", MainMenuBarArtFrame, 30, 30, "RIGHT", "MainMenuBarBackpackButton", "LEFT", -5, 0)
for i = 1, 3 do F("CharacterBag" .. i .. "Slot", MainMenuBarArtFrame, 30, 30, "RIGHT", "CharacterBag" .. (i - 1) .. "Slot", "LEFT", -4, 0) end

F("MultiBarBottomLeft", UIParent, 500, 38, "BOTTOMLEFT", ActionButton1, "TOPLEFT", 0, 17)
Row("MultiBarBottomLeftButton", MultiBarBottomLeft, 12, 36, 6, "BOTTOMLEFT", MultiBarBottomLeft, "BOTTOMLEFT", 0, 0)
F("MultiBarBottomRight", UIParent, 500, 38, "LEFT", MultiBarBottomLeft, "RIGHT", 6, 0)
Row("MultiBarBottomRightButton", MultiBarBottomRight, 12, 36, 6, "BOTTOMLEFT", MultiBarBottomRight, "BOTTOMLEFT", 0, 0)
F("MultiBarRight", UIParent, 38, 500, "BOTTOMRIGHT", UIParent, "BOTTOMRIGHT", 0, 98)
Column("MultiBarRightButton", MultiBarRight, 12, 36, 6, "TOPRIGHT", MultiBarRight, "TOPRIGHT", 0, 0)
F("MultiBarLeft", UIParent, 38, 500, "TOPRIGHT", MultiBarRight, "TOPLEFT", -5, 0)
Column("MultiBarLeftButton", MultiBarLeft, 12, 36, 6, "TOPRIGHT", MultiBarLeft, "TOPRIGHT", 0, 0)
MultiBarLeft:Hide()

F("PetActionBarFrame", MainMenuBar, 509, 43, "TOPLEFT", MainMenuBar, "BOTTOMLEFT", 36, 97)
T("SlidingActionBarTexture0", PetActionBarFrame) T("SlidingActionBarTexture1", PetActionBarFrame)
Row("PetActionButton", PetActionBarFrame, 10, 30, 8, "BOTTOMLEFT", PetActionBarFrame, "BOTTOMLEFT", 36, 2)
F("ShapeshiftBarFrame", MainMenuBar, 29, 32, "BOTTOMLEFT", MainMenuBar, "TOPLEFT", 30, 0)
for _, n in ipairs({ "ShapeshiftBarLeft", "ShapeshiftBarMiddle", "ShapeshiftBarRight" }) do T(n, ShapeshiftBarFrame) end
Row("ShapeshiftButton", ShapeshiftBarFrame, 10, 30, 7, "BOTTOMLEFT", ShapeshiftBarFrame, "BOTTOMLEFT", 12, 3)

F("PlayerFrame", UIParent, 232, 100, "TOPLEFT", UIParent, "TOPLEFT", -19, -4)
F("TargetFrame", UIParent, 232, 100, "TOPLEFT", UIParent, "TOPLEFT", 250, -4)
F("FocusFrame", UIParent, 232, 100, "TOPLEFT", UIParent, "TOPLEFT", 250, -240)
F("PartyMemberFrame1", UIParent, 128, 53, "TOPLEFT", UIParent, "TOPLEFT", 10, -160)
for i = 2, 4 do F("PartyMemberFrame" .. i, UIParent, 128, 53, "TOPLEFT", "PartyMemberFrame" .. (i - 1), "BOTTOMLEFT", 0, -10) end
F("MinimapCluster", UIParent, 192, 192, "TOPRIGHT", UIParent, "TOPRIGHT", 0, 0)
F("ConsolidatedBuffs", UIParent, 16, 16, "TOPRIGHT", UIParent, "TOPRIGHT", -180, -13)
F("BuffFrame", UIParent, 30, 30, "TOPRIGHT", ConsolidatedBuffs, "TOPRIGHT", 0, 0)
F("TemporaryEnchantFrame", UIParent, 30, 30, "TOPRIGHT", ConsolidatedBuffs, "TOPRIGHT", 0, 0)
F("CastingBarFrame", UIParent, 195, 13, "BOTTOM", UIParent, "BOTTOM", 0, 115)
F("WatchFrame", UIParent, 204, 140, "TOPRIGHT", MinimapCluster, "BOTTOMRIGHT", 0, 20)
WatchFrame:SetPoint("BOTTOMRIGHT", UIParent, "BOTTOMRIGHT", 0, 100)
F("ChatFrame1", UIParent, 430, 120, "BOTTOMLEFT", UIParent, "BOTTOMLEFT", 32, 95)
F("GameMenuFrame", UIParent, 195, 240, "CENTER")
GameMenuFrame:Hide()
F("GameMenuButtonUIOptions", GameMenuFrame, 144, 21, "TOP", GameMenuFrame, "TOP", 0, -80)
F("GameMenuButtonKeybindings", GameMenuFrame, 144, 21, "TOP", GameMenuButtonUIOptions, "BOTTOM", 0, -1)
F("CenturionPlayerComboFrame", PlayerFrame, 60, 12, "TOP", PlayerFrame, "TOPLEFT", 100, -80)
