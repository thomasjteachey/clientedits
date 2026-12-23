-- Drives CenturionEditMode.lua through the mock: open, drag, save, Modern
-- style, bar settings, combat, revert, Classic again, delete.
-- run: python3 run_lua.py mock_wow.lua ../CenturionEditMode.lua test_editmode.lua

local passed = 0
local function check(cond, msg)
	if not cond then error("FAIL: " .. msg, 2) end
	passed = passed + 1
	print("ok   " .. msg)
end
local function near(a, b, tolerance) return a and b and math.abs(a - b) <= (tolerance or 0.5) end
local function left(f) local l = f:ScreenRect() return l end
local function top(f) local _, _, _, t = f:ScreenRect() return t end

local function overlayOf(key)
	for _, c in ipairs(CenturionEditModeOverlays.children) do
		if c.sys and c.sys.key == key then return c end
	end
end
local function drag(key, dx, dy)
	local o = assert(overlayOf(key), "no box " .. key)
	assert(o:IsShown(), key .. " box hidden")
	MOCK.cursorX, MOCK.cursorY = 900, 500
	o.scripts.OnMouseDown(o, "LeftButton")
	MOCK.cursorX, MOCK.cursorY = 900 + dx * 0.5, 500 + dy * 0.5
	o.scripts.OnUpdate(o, 0.016)
	MOCK.cursorX, MOCK.cursorY = 900 + dx, 500 + dy
	o.scripts.OnUpdate(o, 0.016)
	o.scripts.OnMouseUp(o, "LeftButton")
end
local function click(key)
	local o = assert(overlayOf(key), "no box " .. key)
	MOCK.cursorX, MOCK.cursorY = 900, 500
	o.scripts.OnMouseDown(o, "LeftButton")
	o.scripts.OnMouseUp(o, "LeftButton")
end
local function pick(dropDown, value)
	for _, info in ipairs(dropDown.menu) do
		if info.arg1 == value then info.func(nil, info.arg1) return end
	end
	error("no menu entry " .. tostring(value))
end

-- stock positions, before anything loads
local stock = {
	player = left(PlayerFrame), ab1 = left(ActionButton1), ab1top = top(ActionButton1),
	bl1 = left(MultiBarBottomLeftButton1), bl1top = top(MultiBarBottomLeftButton1),
	cast = top(CastingBarFrame),
}

FireEvent("PLAYER_LOGIN")
local db = CENTURION_EDIT_MODE
check(type(db) == "table" and db.layouts and db.active, "saved table created at login")
check(GameMenuButtonEditMode and GameMenuButtonEditMode.text == "Edit Mode", "Escape menu has an Edit Mode button")
check(select(2, GameMenuButtonKeybindings:GetPoint(1)) == GameMenuButtonEditMode, "Key Bindings moved under it")
check(GameMenuFrame.h == 261, "Escape menu grew by one button")
check(near(left(PlayerFrame), stock.player) and #ActionButton1.points == 1
	and ActionButton1.points[1][2] == MainMenuBarArtFrame, "Classic layout leaves the stock UI alone")

-- open --------------------------------------------------------------------
SlashCmdList.CENTURIONEDITMODE()
check(CenturionEditModeManager:IsShown() and CenturionEditModeOverlays:IsShown(), "/editmode opens the window and boxes")
check(CenturionEditModeGrid:IsShown(), "grid shows")
check(overlayOf("ClassicBar"):IsShown() and not overlayOf("MainBar"):IsShown()
	and not overlayOf("MicroMenu"):IsShown(), "Classic style: one Action Bar 1 box, no micro menu box")
local _, _, w = overlayOf("MultiBarBottomLeft"):GetRect()
check(near(w, 12 * 36 + 11 * 6), "untouched Action Bar 2 box covers its buttons (" .. tostring(w) .. ")")
check(near(left(MultiBarBottomLeftButton1), stock.bl1), "drawing the box did not move Action Bar 2")

-- drag the player frame -----------------------------------------------------
drag("PlayerFrame", 301, -203)
check(near(left(PlayerFrame), stock.player + 301, 8), "player frame follows the drag (" .. left(PlayerFrame) - stock.player .. ")")
check(CenturionEditModeSave:IsEnabled(), "Save lights up after a change")

CenturionEditModeSave.scripts.OnClick(CenturionEditModeSave)
check(MOCK.popups.CENTURION_EDITMODE_NEW_LAYOUT, "saving Classic asks for a name")
PressPopup("CENTURION_EDITMODE_NEW_LAYOUT", 1, "Classic")
check(MOCK.popups.CENTURION_EDITMODE_NEW_LAYOUT and not db.layouts.Classic, "the name Classic is refused")
PressPopup("CENTURION_EDITMODE_NEW_LAYOUT", 1, "Mine")
check(db.layouts.Mine and db.layouts.Mine.PlayerFrame and db.active["Centurion-Tester"] == "Mine", "saved as Mine and made active")
check(not CenturionEditModeSave:IsEnabled(), "nothing left to save")

-- Modern style ----------------------------------------------------------
click("ClassicBar")
check(CenturionEditModeSettings:IsShown() and CenturionEditModeSettings.title.text == "Action Bar 1", "clicking a box opens its settings")
local page = CenturionEditModeSettings.pages.ClassicBar
pick(page.controls[1], "modern")
check(overlayOf("MainBar"):IsShown() and not overlayOf("ClassicBar"):IsShown(), "Modern: Action Bar 1 has its own box")
check(overlayOf("MicroMenu"):IsShown() and overlayOf("Bags"):IsShown() and overlayOf("XPBar"):IsShown(), "Modern: micro menu, bags and XP bar boxes")
check(MainMenuBarTexture0.alpha == 0 and ActionBarUpButton.alpha == 0, "Modern hides the bar art")
check(ActionButton1.points[1][2] == CenturionEditModeMainBarHolder, "action buttons sit on the holder")
check(near(left(ActionButton1), stock.ab1) and near(top(ActionButton1), stock.ab1top), "switching style keeps the buttons in place")
check(BonusActionButton5.points[1][2] == ActionButton5, "stance page buttons follow their action button")

page = CenturionEditModeSettings.pages.MainBar
check(page and CenturionEditModeSettings.title.text == "Action Bar 1", "settings switch to the Modern bar")
page.controls[4]:SetValue(2)          -- rows
check(near(CenturionEditModeMainBarHolder.w, 6 * 42 - 6) and near(CenturionEditModeMainBarHolder.h, 78), "2 rows: 6 wide, 2 high")
check(near(left(ActionButton7), left(ActionButton1)) and near(top(ActionButton7), top(ActionButton1) - 42), "button 7 starts row 2")
page.controls[5]:SetValue(8)          -- icons
check(ActionButton9.alpha == 0 and not ActionButton9.mouse and ActionButton8.alpha == 1, "8 icons hides 9-12")
page.controls[5]:SetValue(12)
check(ActionButton9.alpha == 1 and ActionButton9.mouse, "back to 12 shows them")
pick(page.controls[3], "V")
check(near(left(ActionButton2), left(ActionButton1)), "vertical: button 2 under button 1")
page.controls[2]:SetValue(150)        -- size
check(near(ActionButton1:GetEffectiveScale(), 1.5) and near(CenturionEditModeMainBarHolder:GetEffectiveScale(), 1.5), "size 150% scales buttons and holder alike")

-- another bar, untouched until now ----------------------------------------
drag("MultiBarBottomLeft", 0, 200)
check(MultiBarBottomLeftButton1.points[1][2] == CenturionEditModeMultiBarBottomLeftHolder, "Action Bar 2 buttons moved onto the holder")
check(near(top(MultiBarBottomLeftButton1), stock.bl1top + 200, 8), "Action Bar 2 moved up 200 (" .. top(MultiBarBottomLeftButton1) - stock.bl1top .. ")")
page = CenturionEditModeSettings.pages.MultiBarBottomLeft
pick(page.controls[2], "combat")
check(MOCK.drivers[MultiBarBottomLeft] == "[combat] show; hide", "In combat visibility drives the bar")
page.controls[1].checked = nil      -- the click unticks it before OnClick runs
page.controls[1].scripts.OnClick(page.controls[1])
check(SHOW_MULTI_ACTIONBAR_1 == nil and not MOCK.drivers[MultiBarBottomLeft], "turning the bar off drops the driver")

-- cast bar leaves the frame manager --------------------------------------------
drag("CastBar", 0, 300)
UIParent_ManageFramePositions()
check(CastingBarFrame.ignoreFramePositionManager and near(top(CastingBarFrame), stock.cast + 300, 8), "cast bar stays where it was put")

-- quest tracker survives the manager re-anchoring it
drag("Objectives", -400, -100)
local trackerLeft = left(WatchFrame)
UIParent_ManageFramePositions()
check(near(left(WatchFrame), trackerLeft) and #WatchFrame.points == 1, "quest tracker put back after the manager")

-- combat ------------------------------------------------------------------
local playerLeft = left(PlayerFrame)
MOCK.combat = true
FireEvent("PLAYER_REGEN_DISABLED")
check(not CenturionEditModeManager:IsShown() and not CenturionEditModeOverlays:IsShown(), "combat closes Edit Mode")
PlayerFrame:SetPoint("TOPLEFT", UIParent, "TOPLEFT", -19, -4)      -- vehicle slide
check(near(left(PlayerFrame), stock.player), "in combat the slide is left alone")
MOCK.combat = false
FireEvent("PLAYER_REGEN_ENABLED")
check(near(left(PlayerFrame), playerLeft), "after combat the player frame goes back")
SlashCmdList.CENTURIONEDITMODE()
check(CenturionEditModeSave:IsEnabled(), "unsaved changes survive combat")
PlayerFrame:SetPoint("TOPLEFT", UIParent, "TOPLEFT", -19, -4)
check(near(left(PlayerFrame), playerLeft), "out of combat a stock SetPoint is undone at once")

-- revert --------------------------------------------------------------------
CenturionEditModeRevert.scripts.OnClick(CenturionEditModeRevert)
check(MainMenuBarTexture0.alpha == 1 and ActionButton1.points[1][2] == MainMenuBarArtFrame, "revert brings back the saved Classic bar")
check(not CastingBarFrame.ignoreFramePositionManager and near(top(CastingBarFrame), stock.cast), "revert gives the cast bar back to the manager")
check(near(left(MultiBarBottomLeftButton1), stock.bl1), "revert puts Action Bar 2 back")
check(near(left(PlayerFrame), playerLeft), "the saved player frame position stays")

-- closing with unsaved changes asks -------------------------------------------
drag("TargetFrame", 100, 0)
CenturionEditModeManager:Hide()
check(MOCK.popups.CENTURION_EDITMODE_UNSAVED, "closing with unsaved changes asks")
PressPopup("CENTURION_EDITMODE_UNSAVED", 2)
check(not CenturionEditModeOverlays:IsShown() and not db.layouts.Mine.TargetFrame, "Discard closes and drops the change")

-- back to Classic, then delete --------------------------------------------------
SlashCmdList.CENTURIONEDITMODE()
pick(CenturionEditModeLayoutDropDown, "Classic")
check(near(left(PlayerFrame), stock.player) and db.active["Centurion-Tester"] == nil, "Classic puts the player frame back")
pick(CenturionEditModeLayoutDropDown, "Mine")
check(near(left(PlayerFrame), playerLeft), "picking Mine again applies it")
local menu = CenturionEditModeLayoutDropDown.menu
for _, info in ipairs(menu) do
	if info.text and info.text:find("Delete") then info.func() end
end
PressPopup("CENTURION_EDITMODE_DELETE_LAYOUT", 1)
check(not db.layouts.Mine and near(left(PlayerFrame), stock.player), "deleting the layout returns to Classic")

-- the Modern preset (WoW Forever's) -----------------------------------------------
local stockChat = { w = ChatFrame1.w, h = ChatFrame1.h }
local function screen(f) local l, b, r, t = f:ScreenRect() return { l = l, b = b, r = r, t = t } end
local function hasEntry(pattern)
	for _, info in ipairs(CenturionEditModeLayoutDropDown.menu) do
		if info.text and info.text:find(pattern) then return true end
	end
end
pick(CenturionEditModeLayoutDropDown, "Modern")
check(db.active["Centurion-Tester"] == "Modern" and not db.layouts.Modern, "Modern is a preset a character can pick")
local pf, tf, ff = screen(PlayerFrame), screen(TargetFrame), screen(FocusFrame)
check(near(pf.r, SCREEN_W / 2 - 300) and near(pf.b, 250), "Modern: player frame ends 300 left of centre, 250 up")
check(near(tf.l, SCREEN_W / 2 + 300) and near(tf.b, 250), "Modern: target frame starts 300 right of centre")
check(near(ff.l, SCREEN_W / 2 + 520) and near(ff.b, 265), "Modern: focus frame right of the target")
check(ChatFrame1.w == 430 and ChatFrame1.h == 170, "Modern: chat 430x170")
check(MainMenuBarTexture0.alpha == 1 and ActionButton1.points[1][2] == MainMenuBarArtFrame, "Modern keeps the bar row and its art, as Forever does")
check(hasEntry("Modern") and not hasEntry("Delete") and not hasEntry("Rename"), "a preset can't be renamed or deleted")
drag("FocusFrame", 0, 50)
check(FocusFrame.points[1][1] == FocusFrame.points[1][3] and not db.layouts.Modern, "a dragged frame anchors point to point; the preset is untouched")
CenturionEditModeSave.scripts.OnClick(CenturionEditModeSave)
check(MOCK.popups.CENTURION_EDITMODE_NEW_LAYOUT, "saving Modern asks for a name")
PressPopup("CENTURION_EDITMODE_NEW_LAYOUT", 1, "modern")
check(MOCK.popups.CENTURION_EDITMODE_NEW_LAYOUT and not db.layouts.modern, "the name modern is refused")
PressPopup("CENTURION_EDITMODE_NEW_LAYOUT", 1, "Forever")
local saved = db.layouts.Forever
check(saved and saved.PlayerFrame.relativePoint == "BOTTOM" and saved.Chat.height == 170
	and not saved.FocusFrame.relativePoint and db.active["Centurion-Tester"] == "Forever", "saved as Forever: a copy of Modern plus the drag")
pick(CenturionEditModeLayoutDropDown, "Classic")
check(near(left(PlayerFrame), stock.player) and ChatFrame1.w == stockChat.w and ChatFrame1.h == stockChat.h,
	"Classic gives back the player frame and the chat size")
pick(CenturionEditModeLayoutDropDown, "Forever")
check(ChatFrame1.h == 170 and near(screen(PlayerFrame).b, 250), "the saved copy applies like the preset")
pick(CenturionEditModeLayoutDropDown, "Classic")
CenturionEditModeManager:Hide()
check(not CenturionEditModeOverlays:IsShown(), "closes without asking when nothing changed")

print(passed .. " checks passed")
