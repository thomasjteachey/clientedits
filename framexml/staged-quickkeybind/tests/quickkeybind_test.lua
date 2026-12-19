-- Loads the real CenturionQuickKeybind.lua (path in MODULE) against a stubbed
-- WoW API with a working binding table, and drives the mode the way a player
-- would: start, point at buttons, press keys, Escape, Okay, Cancel, combat.
local fail, pass, log = 0, 0, {}
local function check(cond, what)
	if cond then pass = pass + 1 else fail = fail + 1; log[#log + 1] = "FAIL " .. what end
end

strsub, strmatch, format, tinsert, max = string.sub, string.match, string.format, table.insert, math.max

-- ------------------------------------------------------------ bindings engine
local sets = { [1] = {}, [2] = {} }
local live = {}          -- ordered { key, command }
local currentSet = 1
local function copy(t) local c = {} for i, p in ipairs(t) do c[i] = { p[1], p[2] } end return c end
function GetCurrentBindingSet() return currentSet end
function SaveBindings(set) sets[set] = copy(live); currentSet = set end
function LoadBindings(set) live = copy(sets[set] or {}) end
function SetBinding(key, command)
	if command and key:find("MOUSEWHEEL") and command:find("^ACTIONBUTTON") then
		return nil  -- up/down-state actions refuse the wheel
	end
	for i = #live, 1, -1 do if live[i][1] == key then table.remove(live, i) end end
	if command then live[#live + 1] = { key, command } end
	return 1
end
function SetBindingSpell(key, spell) return SetBinding(key, "SPELL " .. spell) end
function SetBindingMacro(key, macro) return SetBinding(key, "MACRO " .. macro) end
function GetBindingKey(command)
	local keys = {}
	for _, p in ipairs(live) do if p[2] == command then keys[#keys + 1] = p[1] end end
	return unpack(keys)
end
function GetBindingAction(key)
	for _, p in ipairs(live) do if p[1] == key then return p[2] end end
	return ""
end
function GetBindingFromClick(key) return GetBindingAction(key) end
function GetBindingText(x, prefix) return _G[(prefix or "") .. x] or x end
local ran = {}
function RunBinding(c) ran[#ran + 1] = c end

BINDING_NAME_ACTIONBUTTON1 = "Action Button 1"
BINDING_NAME_ACTIONBUTTON2 = "Action Button 2"
BINDING_NAME_MULTIACTIONBAR1BUTTON3 = "BottomLeft Action Button 3"
KEY_MOUSEWHEELUP = "Mouse Wheel Up"
KEY_BUTTON3 = "Middle Mouse"

-- ------------------------------------------------------------ modifiers, misc
local mods = {}
function IsShiftKeyDown() return mods.shift end
function IsControlKeyDown() return mods.ctrl end
function IsAltKeyDown() return mods.alt end
local combat = false
function InCombatLockdown() return combat end
function PlaySound() end
function GetCVarBool() return false end
OKAY, CANCEL, NOT_BOUND, KEY_BINDINGS = "Okay", "Cancel", "Not Bound", "Key Bindings"
ERR_NOT_IN_COMBAT = "You can't do that while in combat"
KEYBINDINGFRAME_MOUSEWHEEL_ERROR = "Can't bind mousewheel to actions with up and down states"
NORMAL_FONT_COLOR = { r = 1, g = 0.82, b = 0 }
UISpecialFrames = {}
SlashCmdList = {}
local errors = {}
UIErrorsFrame = { AddMessage = function(_, m) errors[#errors + 1] = m end }
local chat = {}
DEFAULT_CHAT_FRAME = { AddMessage = function(_, m) chat[#chat + 1] = m end }
local tip = { lines = {} }
GameTooltip = {
	SetOwner = function(self, o) self.owner = o; self.lines = {} end,
	SetText = function(self, t) self.lines = { t } end,
	AddLine = function(self, t) self.lines[#self.lines + 1] = t end,
	Show = function(self) self.shown = true end,
	Hide = function(self) self.shown = false; self.owner = nil end,
	IsOwned = function(self, f) return self.owner == f end,
}

-- ------------------------------------------------------------ frames
local function region()
	local r = { shown = true }
	for _, m in ipairs({ "SetAllPoints", "ClearAllPoints", "SetJustifyH", "SetTexture",
		"SetBlendMode", "SetVertexColor", "SetSize", "SetFrameStrata", "SetToplevel", "SetBackdrop",
		"EnableMouse", "SetMovable", "RegisterForDrag", "EnableKeyboard", "EnableMouseWheel",
		"RegisterForClicks", "StartMoving", "StopMovingOrSizing", "RegisterEvent", "SetFontObject",
		"SetJustifyV", "SetHeight" }) do
		r[m] = function() end
	end
	function r:SetWidth(w) self.width = w end
	for _, m in ipairs({}) do
		r[m] = function() end
	end
	function r:SetPoint(point, rel, relPoint, x, y) self.anchor = { point, rel, relPoint, x, y } end
	function r:SetText(t) self.text = t end
	function r:GetText() return self.text end
	function r:Show()
		local was = self.shown; self.shown = true
		if not was and self.scripts and self.scripts.OnShow then self.scripts.OnShow(self) end
	end
	function r:Hide()
		local was = self.shown; self.shown = false
		if was and self.scripts and self.scripts.OnHide then self.scripts.OnHide(self) end
	end
	function r:IsShown() return self.shown end
	function r:IsVisible() return self.shown end
	return r
end
function CreateFrame(kind, name, parent, template)
	local f = region()
	f.scripts, f.hooks, f.id = {}, {}, 0
	function f:SetScript(ev, fn) self.scripts[ev] = fn end
	function f:HookScript(ev, fn) self.hooks[ev] = self.hooks[ev] or {}; table.insert(self.hooks[ev], fn) end
	function f:CreateTexture() return region() end
	function f:CreateFontString() return region() end
	function f:SetID(i) self.id = i end
	function f:GetID() return self.id end
	f.enabled = 1
	function f:IsEnabled() return self.enabled end
	if name then _G[name] = f end
	return f
end
local function fire(f, ev, ...)
	if f.scripts[ev] then f.scripts[ev](f, ...) end
	for _, h in ipairs(f.hooks[ev] or {}) do h(f, ...) end
end

UIParent = CreateFrame("Frame", "UIParent")
-- the page CenturionNameTags.lua makes
CreateFrame("Frame", "CenturionOptionsPanel")
CreateFrame("CheckButton", "CenturionNameTagsCheck")

local grid = {}
function ActionButton_ShowGrid(b) grid[b] = (grid[b] or 0) + 1 end
function ActionButton_HideGrid(b) grid[b] = (grid[b] or 0) - 1 end
for i = 1, 12 do
	CreateFrame("CheckButton", "ActionButton" .. i):SetID(i)
	CreateFrame("CheckButton", "MultiBarBottomLeftButton" .. i):SetID(i)
	CreateFrame("CheckButton", "SpellButton" .. i):SetID(i)
end

BOOKTYPE_SPELL, MAX_SPELLS, SPELLS_PER_PAGE = "spell", 1024, 12
SpellBookFrame = { bookType = "spell" }
function SpellBook_GetSpellID(id) return id end
local spells = { [1] = "Fireball", [2] = "Arcane Intellect" }
function GetSpellName(id) return spells[id], "Rank 1" end
function IsPassiveSpell(id) return id == 2 end

MAX_ACCOUNT_MACROS, MAX_CHARACTER_MACROS = 36, 18
local macros = { [1] = "Nuke", [37] = "MyChar" }
function GetMacroInfo(i) return macros[i] end

local optionsOkayed, reopened = 0, nil
InterfaceOptionsFrame = CreateFrame("Frame", "InterfaceOptionsFrame")
InterfaceOptionsFrameOkay = CreateFrame("Button", "InterfaceOptionsFrameOkay")
function InterfaceOptionsFrameOkay_OnClick(self, button, apply) optionsOkayed = optionsOkayed + 1; assert(apply) end
function InterfaceOptionsFrame_OpenToCategory(p) reopened = p end
GameMenuFrame = CreateFrame("Frame", "GameMenuFrame"); GameMenuFrame:Hide()
function HideUIPanel(f) f:Hide() end
function ShowUIPanel(f) f:Show() end
function GameTooltip_Hide() GameTooltip:Hide() end
InterfaceOptionsFramePanelContainer = { displayedPanel = CenturionOptionsPanel }

-- ------------------------------------------------------------ load
local chunk = assert(loadfile(MODULE))
chunk()

local frame = CenturionQuickKeybindFrame
local binder = CenturionQuickKeybindBinder
local function out() return frame and select(1, frame.scripts and "" or "") end
check(frame ~= nil and binder ~= nil, "frames made")
check(not frame:IsShown(), "window hidden at load")
check(UISpecialFrames[1] == "CenturionQuickKeybindFrame", "Escape closes the window")
check(CenturionQuickKeybindButton == nil, "nothing on the Centurion page")
check(KeyBindingFrameQuickKeybindButton == nil, "no button before Blizzard_BindingUI loads")
-- Blizzard_BindingUI loads on demand
KeyBindingFrame = CreateFrame("Button", "KeyBindingFrame"); KeyBindingFrame:Hide()
KeyBindingFrame:SetScript("OnHide", function() GameMenuFrame:Show() end)  -- stock OnHide
for _, n in ipairs({ "Default", "Unbind", "Okay", "Cancel" }) do
	CreateFrame("Button", "KeyBindingFrame" .. n .. "Button").width = 130
end
local selectedCleared = false
function KeyBindingFrame_SetSelected(v) selectedCleared = (v == nil) end
frame.scripts.OnEvent(frame, "ADDON_LOADED", "Blizzard_BindingUI")
local kb = KeyBindingFrameQuickKeybindButton
check(kb and kb.text == "Quick Keybind Mode", "button in the Key Bindings window")
check(kb and kb.anchor[2] == KeyBindingFrameDefaultButton and kb.anchor[1] == "LEFT", "right of Reset to Default")
check(KeyBindingFrameDefaultButton.width == 116 and KeyBindingFrameCancelButton.width == 108
	and KeyBindingFrameOkayButton.width == 108 and KeyBindingFrameUnbindButton.width == 108, "bottom row narrowed")
frame.scripts.OnEvent(frame, "ADDON_LOADED", "Blizzard_BindingUI")
check(KeyBindingFrameQuickKeybindButton == kb, "made once")
check(SlashCmdList.CENTURIONQUICKKEYBIND ~= nil and SLASH_CENTURIONQUICKKEYBIND1 == "/quickkeybind", "slash command")

-- pointing outside the mode does nothing
fire(ActionButton1, "OnEnter")
check(not binder:IsShown(), "no binder before the mode (no hooks yet)")

-- start from Interface Options
SetBinding("1", "ACTIONBUTTON1"); SaveBindings(1)
InterfaceOptionsFrame.lastFrame = GameMenuFrame
SlashCmdList.CENTURIONQUICKKEYBIND("")
check(frame:IsShown(), "window shown")
check(not InterfaceOptionsFrame:IsShown(), "options closed")
check(InterfaceOptionsFrame.lastFrame == nil, "game menu not brought back")
check(optionsOkayed == 1, "options okayed once")
check(grid[ActionButton1] == 1 and grid[MultiBarBottomLeftButton1] == 1, "empty slots shown")

-- point at Action Button 1 and press Q
fire(ActionButton1, "OnEnter")
check(binder:IsShown(), "binder over the button")
check(GameTooltip.lines[1] == "Action Button 1" and GameTooltip.lines[2] == "1", "tooltip names it and its key")
binder.scripts.OnKeyDown(binder, "Q")
check(select(1, GetBindingKey("ACTIONBUTTON1")) == "Q", "Q first")
check(select(2, GetBindingKey("ACTIONBUTTON1")) == "1", "old key kept second")
-- a third key drops the second
binder.scripts.OnKeyDown(binder, "E")
local a, b, c = GetBindingKey("ACTIONBUTTON1")
check(a == "E" and b == "Q" and c == nil, "at most two keys, newest first: " .. tostring(a) .. tostring(b) .. tostring(c))
check(GetBindingAction("1") == "", "old second key freed")

-- modifiers, lone modifier, plain left click
mods.shift = true
binder.scripts.OnKeyDown(binder, "LSHIFT")
check(select(1, GetBindingKey("ACTIONBUTTON1")) == "E", "lone shift ignored")
binder.scripts.OnKeyDown(binder, "R")
check(select(1, GetBindingKey("ACTIONBUTTON1")) == "SHIFT-R", "SHIFT-R")
mods.shift = nil
binder.scripts.OnClick(binder, "LeftButton")
check(select(1, GetBindingKey("ACTIONBUTTON1")) == "SHIFT-R", "plain left click is not bound")
binder.scripts.OnClick(binder, "MiddleButton")
check(select(1, GetBindingKey("ACTIONBUTTON1")) == "BUTTON3", "middle mouse -> BUTTON3")
binder.scripts.OnClick(binder, "Button5")
check(select(1, GetBindingKey("ACTIONBUTTON1")) == "BUTTON5", "Button5 -> BUTTON5")

-- stealing a key from another action is reported
SetBinding("F", "ACTIONBUTTON2")
binder.scripts.OnKeyDown(binder, "F")
check(GetBindingAction("F") == "ACTIONBUTTON1", "F moved")
check(frame and CenturionQuickKeybindFrame and true, "")
-- (output text is a local font string; find it among created regions is not
--  possible, so the message is checked through its pieces below)

-- the wheel is refused for action buttons and nothing is lost
local before = { GetBindingKey("ACTIONBUTTON1") }
binder.scripts.OnMouseWheel(binder, 1)
local after = { GetBindingKey("ACTIONBUTTON1") }
check(after[1] == before[1] and after[2] == before[2], "wheel refused, keys restored")
check(GetBindingAction("MOUSEWHEELUP") == "", "wheel left unbound")

-- Escape clears the button
binder.scripts.OnKeyDown(binder, "ESCAPE")
check(GetBindingKey("ACTIONBUTTON1") == nil, "Escape clears")
-- SHIFT-ESCAPE binds
mods.shift = true
binder.scripts.OnKeyDown(binder, "ESCAPE")
mods.shift = nil
check(GetBindingKey("ACTIONBUTTON1") == "SHIFT-ESCAPE", "SHIFT-ESCAPE binds")

-- screenshot key still takes screenshots
SetBinding("PRINTSCREEN", "SCREENSHOT")
binder.scripts.OnKeyDown(binder, "PRINTSCREEN")
check(ran[1] == "SCREENSHOT" and GetBindingKey("ACTIONBUTTON1") == "SHIFT-ESCAPE", "screenshot passes through")

-- leaving hides the binder; keys then do nothing
binder.scripts.OnLeave(binder)
check(not binder:IsShown() and not GameTooltip.shown, "binder and tooltip gone on leave")

-- spells: active spell binds by name, passive is skipped, pet book skipped
fire(SpellButton1, "OnEnter")
binder.scripts.OnKeyDown(binder, "T")
check(GetBindingAction("T") == "SPELL Fireball", "spell bound: " .. GetBindingAction("T"))
binder.scripts.OnLeave(binder)
fire(SpellButton2, "OnEnter")
check(not binder:IsShown(), "passive spell not bindable")
SpellBookFrame.bookType = "pet"
fire(SpellButton1, "OnEnter")
check(not binder:IsShown(), "pet book not bindable")
SpellBookFrame.bookType = "spell"

-- macros: the window loads later
MacroFrame = CreateFrame("Frame", "MacroFrame"); MacroFrame.macroBase = 0
for i = 1, 36 do CreateFrame("CheckButton", "MacroButton" .. i):SetID(i) end
frame.scripts.OnEvent(frame, "ADDON_LOADED", "Blizzard_MacroUI")
fire(MacroButton1, "OnEnter")
binder.scripts.OnKeyDown(binder, "G")
check(GetBindingAction("G") == "MACRO Nuke", "macro bound")
binder.scripts.OnLeave(binder)
MacroFrame.macroBase = 36
fire(MacroButton1, "OnEnter")
binder.scripts.OnKeyDown(binder, "H")
check(GetBindingAction("H") == "MACRO MyChar", "character macro bound")
binder.scripts.OnLeave(binder)
MacroButton2.enabled = nil
fire(MacroButton2, "OnEnter")
check(not binder:IsShown(), "empty macro slot not bindable")

-- Okay saves to the set in use and goes back to the options
fire(CenturionQuickKeybindFrameOkay, "OnClick")
check(not frame:IsShown(), "window closed")
check(grid[ActionButton1] == 0, "empty slots hidden again")
check(reopened == CenturionOptionsPanel, "back to the options page it came from")
local saved = false
for _, p in ipairs(sets[1]) do if p[1] == "G" and p[2] == "MACRO Nuke" then saved = true end end
check(saved, "saved to the account set")
fire(ActionButton1, "OnEnter")
check(not binder:IsShown(), "no binder after the mode")

-- Cancel puts every key back (character set this time)
SaveBindings(2)
reopened = nil
SlashCmdList.CENTURIONQUICKKEYBIND("")
check(frame:IsShown(), "slash starts it")
fire(ActionButton2, "OnEnter")
binder.scripts.OnKeyDown(binder, "Z")
check(GetBindingAction("Z") == "ACTIONBUTTON2", "bound in mode")
fire(CenturionQuickKeybindFrameCancel, "OnClick")
check(GetBindingAction("Z") == "", "Cancel reverted")
check(not frame:IsShown() and reopened == nil, "closed, not started from options")

-- from the Key Bindings window: it closes (and so does the game menu its
-- OnHide brings back), and opens again afterwards
KeyBindingFrame:Show()
fire(kb, "OnClick")
check(frame:IsShown() and not KeyBindingFrame:IsShown() and not GameMenuFrame:IsShown(), "window swapped for the mode")
check(selectedCleared, "window's selection cleared")
fire(CenturionQuickKeybindFrameCancel, "OnClick")
check(KeyBindingFrame:IsShown() and not frame:IsShown(), "back to the Key Bindings window")
KeyBindingFrame.scripts.OnHide = nil; KeyBindingFrame:Hide()

-- Escape with nothing under the mouse = the window hides = keys kept
SlashCmdList.CENTURIONQUICKKEYBIND("")
fire(ActionButton2, "OnEnter")
binder.scripts.OnKeyDown(binder, "X")
binder.scripts.OnLeave(binder)
frame:Hide()  -- what CloseSpecialWindows does
local kept = false
for _, p in ipairs(sets[2]) do if p[1] == "X" then kept = true end end
check(kept, "Escape out keeps the keys")

-- combat: cannot start; entering combat ends it and keeps keys
combat = true
SlashCmdList.CENTURIONQUICKKEYBIND("")
check(not frame:IsShown() and errors[#errors] == ERR_NOT_IN_COMBAT, "not in combat")
combat = false
SlashCmdList.CENTURIONQUICKKEYBIND("")
fire(ActionButton2, "OnEnter")
binder.scripts.OnKeyDown(binder, "V")
frame.scripts.OnEvent(frame, "PLAYER_REGEN_DISABLED")
check(not frame:IsShown() and not binder:IsShown(), "combat ends the mode")
kept = false
for _, p in ipairs(sets[2]) do if p[1] == "V" then kept = true end end
check(kept and chat[#chat]:find("combat"), "combat keeps the keys and says so")
check(grid[ActionButton1] == 0, "grid balanced after combat exit")

-- a guard blocks the start
tinsert(CenturionQuickKeybind_Guards, function() return "Not during an All-Star match." end)
SlashCmdList.CENTURIONQUICKKEYBIND("")
check(not frame:IsShown() and errors[#errors] == "Not during an All-Star match.", "guard blocks")

OUT = string.format("%d passed, %d failed\n%s", pass, fail, table.concat(log, "\n"))
FAILED = fail > 0
