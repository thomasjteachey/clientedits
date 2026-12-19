-- Frames set up the way the Centurion modules (tc-lplus clientedits/addons)
-- do it: created at load, registered with CenturionEditMode_RegisterSystem
-- at PLAYER_LOGIN by a frame made before CenturionEditMode.lua loads, so the
-- registration runs before Edit Mode has read its saved layouts.
-- run: python3 run_lua.py mock_wow.lua module_frames.lua ../CenturionEditMode.lua test_modules.lua

-- the res timer hangs under a score row and re-anchors itself (WSGHelper)
TestScoreRow = CreateFrame("Frame", "TestScoreRow", UIParent)
TestScoreRow:SetSize(200, 20)
TestScoreRow:SetPoint("TOP", UIParent, "TOP", 0, -40)
TestResTimer = CreateFrame("Frame", "TestResTimer", UIParent)
TestResTimer:SetSize(300, 14)
TestResTimer:SetPoint("TOP", UIParent, "TOP", 0, -60)
function TestResTimer.UpdatePosition()
	TestResTimer:ClearAllPoints()
	TestResTimer:SetPoint("TOP", TestScoreRow, "BOTTOM", 0, -10)
end

-- a plain frame that only some classes see (EnergyTicker)
TestTicker = CreateFrame("Frame", "TestTicker", UIParent)
TestTicker:SetSize(120, 10)
TestTicker:SetPoint("CENTER", UIParent, "CENTER", 0, -120)
TestTicker:Hide()

TestWarriorOnly = CreateFrame("Frame", "TestWarriorOnly", UIParent)
TestWarriorOnly:SetSize(50, 50)
TestWarriorOnly:SetPoint("CENTER", UIParent, "CENTER", 0, 0)

local login = CreateFrame("Frame")
login:RegisterEvent("PLAYER_LOGIN")
login:SetScript("OnEvent", function(self)
	self:UnregisterAllEvents()
	MODULE_REGISTERED_BEFORE_DB = (CENTURION_EDIT_MODE.layouts.Mine.ResTimer.point == "TOPLEFT")
	CenturionEditMode_RegisterSystem({
		key = "ResTimer", name = "Graveyard Res Timer", frame = TestResTimer,
		reassert = true, settings = { CenturionEditMode_SIZE },
		Home = function() TestResTimer.UpdatePosition() end,
		Restore = function() TestResTimer.UpdatePosition() end,
	})
	CenturionEditMode_RegisterSystem({
		key = "EnergyTicker", name = "Energy Ticker", frame = TestTicker,
		settings = { CenturionEditMode_SIZE },
		Available = function()
			local _, class = UnitClass("player")
			return class == "ROGUE" or class == "DRUID"
		end,
	})
	CenturionEditMode_RegisterSystem({
		key = "WarriorOnly", name = "Warrior Only", frame = TestWarriorOnly,
		Available = function() local _, class = UnitClass("player") return class == "WARRIOR" end,
	})
end)
