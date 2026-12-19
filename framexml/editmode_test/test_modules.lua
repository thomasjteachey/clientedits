-- Centurion module frames in Edit Mode (see module_frames.lua).
local function check(cond, msg)
	if not cond then error("FAIL: " .. msg, 2) end
	print("ok   " .. msg)
end
local function near(a, b) return a and b and math.abs(a - b) <= 0.5 end
local function overlayOf(key)
	for _, c in ipairs(CenturionEditModeOverlays.children) do
		if c.sys and c.sys.key == key then return c end
	end
end

CENTURION_EDIT_MODE = {
	version = 1, showGrid = false, snap = false, gridSpacing = 40,
	active = { ["Centurion-Tester"] = "Mine" },
	layouts = { Mine = {
		ResTimer = { point = "TOPLEFT", x = 100, y = -200 },
		EnergyTicker = { scale = 1.5 },
	} },
}
FireEvent("PLAYER_LOGIN")
check(MODULE_REGISTERED_BEFORE_DB ~= nil, "module registered at login")

local l, b, r, t = TestResTimer:ScreenRect()
check(near(l, 100) and near(t, 1080 - 200), "res timer where the layout put it")
TestResTimer.UpdatePosition()
l, b, r, t = TestResTimer:ScreenRect()
check(near(l, 100) and near(t, 1080 - 200), "its own re-anchoring is put back")

check(near(TestTicker:GetEffectiveScale(), 1.5), "ticker size 150%")
local tl, tb, tr, tt = TestTicker:ScreenRect()
-- its own anchor offset scales with it, as everywhere in WoW
check(near((tl + tr) / 2, 960) and near((tb + tt) / 2, 540 - 120 * 1.5), "scale-only ticker keeps its own anchor")

CenturionEditMode_Open()
check(overlayOf("ResTimer"):IsShown(), "res timer has a box")
check(overlayOf("EnergyTicker"):IsShown(), "hidden ticker still has a box for a rogue")
check(not overlayOf("WarriorOnly"):IsShown(), "no box where Available says no")

-- drag the res timer 200 right, 100 down
local o = overlayOf("ResTimer")
MOCK.cursorX, MOCK.cursorY = 900, 500
o.scripts.OnMouseDown(o, "LeftButton")
MOCK.cursorX, MOCK.cursorY = 1000, 450
o.scripts.OnUpdate(o, 0.016)
MOCK.cursorX, MOCK.cursorY = 1100, 400
o.scripts.OnUpdate(o, 0.016)
o.scripts.OnMouseUp(o, "LeftButton")
l, b, r, t = TestResTimer:ScreenRect()
check(near(l, 300) and near(t, 1080 - 300), "dragged 200 right and 100 down")
TestResTimer.UpdatePosition()
local l2, _, _, t2 = TestResTimer:ScreenRect()
check(near(l2, l) and near(t2, t), "dragged spot survives its own re-anchoring")

-- Reset to Default on its settings (the drag selected it): back under the score row
check(CenturionEditModeSettings:IsShown(), "drag opened its settings")
CenturionEditModeResetPosition.scripts.OnClick(CenturionEditModeResetPosition)
local rl, rb, rr, rt = TestResTimer:ScreenRect()
local sl, sb = TestScoreRow:ScreenRect()
check(near(rt, sb - 10) and near((rl + rr) / 2, 960), "reset hangs it under the score row again")
TestScoreRow:SetPoint("TOP", UIParent, "TOP", 0, -100)
TestResTimer.UpdatePosition()
local _, _, _, rt2 = TestResTimer:ScreenRect()
check(near(rt2, 1080 - 100 - 20 - 10), "after reset the module places it freely")
print("module checks passed")
