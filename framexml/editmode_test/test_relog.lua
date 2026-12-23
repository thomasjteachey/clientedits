-- Logging in with a saved layout applies it before the player sees the UI.
-- run: python3 run_lua.py mock_wow.lua ../CenturionEditMode.lua test_relog.lua
-- (CENTURION_EDIT_MODE is set here before PLAYER_LOGIN, as the client does)

local function check(cond, msg)
	if not cond then error("FAIL: " .. msg, 2) end
	print("ok   " .. msg)
end
local function near(a, b) return a and b and math.abs(a - b) <= 0.5 end

CENTURION_EDIT_MODE = {
	version = 1, showGrid = false, snap = true, gridSpacing = 40,
	active = { ["Centurion-Tester"] = "Raid", ["Centurion-Alt"] = "Missing", ["Centurion-Old"] = "Modern" },
	layouts = {
		Modern = { TargetFrame = { point = "TOP", x = 0, y = -20 } },
		Raid = {
			MainBar = { style = "modern", rows = 3, point = "BOTTOM", x = 0, y = 40 },
			MicroMenu = { orientation = "V", point = "RIGHT", x = -10, y = 0 },
			PlayerFrame = { point = "CENTER", x = -300, y = -150, scale = 1.2 },
			MultiBarRight = { visibility = "hidden" },
			Chat = { point = "BOTTOMLEFT", x = 20, y = 20, width = 500, height = 200 },
		},
	},
}
FireEvent("PLAYER_LOGIN")
local px, py = PlayerFrame:ScreenRect()
local _, _, pr, pt = PlayerFrame:ScreenRect()
check(near((px + pr) / 2, 960 - 300) and near((py + pt) / 2, 540 - 150), "player frame centred where it was saved")
check(near(PlayerFrame:GetEffectiveScale(), 1.2), "player frame size 120%")
check(MainMenuBarTexture0.alpha == 0, "Modern style hides the art at login")
check(near(CenturionEditModeMainBarHolder.w, 4 * 42 - 6) and near(CenturionEditModeMainBarHolder.h, 3 * 42 - 6), "3 rows of 4")
local hl, hb = CenturionEditModeMainBarHolder:ScreenRect()
check(near(hb, 40), "bar 40 above the bottom edge")
check(near(CenturionEditModeMicroMenuHolder.h, 10 * 36), "micro menu stacked vertically")
check(MOCK.drivers[MultiBarRight] == "hide", "Action Bar 4 hidden by its layout")
check(ChatFrame1.w == 500 and ChatFrame1.h == 200 and ChatFrame1.ignoreFramePositionManager, "chat frame sized and placed")
check(CenturionEditModeGrid:IsShown() == false, "grid stays off until Edit Mode opens")
local db = CENTURION_EDIT_MODE
check(db.layouts["Modern (mine)"] and db.layouts["Modern (mine)"].TargetFrame and not db.layouts.Modern
	and db.active["Centurion-Old"] == "Modern (mine)", "a layout saved as Modern before the preset existed is now Modern (mine)")
print("relog checks passed")
