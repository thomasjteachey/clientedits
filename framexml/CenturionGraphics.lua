-- CenturionGraphics.lua: one switch for every Centurion graphics change, on the
-- Video > Effects page (title row, right). Today it switches the client-tweaks
-- DLL's lighting (ambient occlusion + sun shadows, src/lighting.cpp) and its
-- edge anti-aliasing + sharpening (src/postfx.cpp); later graphics work hangs off
-- the same CVar.
--
-- centurionGraphics is registered by the DLL (src/lighting.cpp), which reads it
-- every frame and saves it to AnimSpeedFix.ini [Lighting] Enabled. The box acts
-- at once - no Okay/Apply, no restart - and stays hidden on a client without the
-- DLL, where GetCVar would raise for the unknown name.

local CVAR = "centurionGraphics";

local function Value()
	local ok, value = pcall(GetCVar, CVAR);
	if ok then
		return value;
	end
end

local panel = VideoOptionsEffectsPanel;
if panel then
	local box = CreateFrame("CheckButton", "VideoOptionsEffectsPanelCenturionGraphics", panel,
		"OptionsSmallCheckButtonTemplate");
	box:SetPoint("TOPRIGHT", panel, "TOPRIGHT", -150, -12);
	_G[box:GetName().."Text"]:SetText("Centurion graphics");
	box.tooltipText = "Centurion's graphics: soft shadows where things meet (ambient "..
		"occlusion), sun shadows cast by nearby objects, smooth edges instead of "..
		"jagged ones (anti-aliasing) and sharper textures.\n\n"..
		"Takes effect at once. Needs Direct3D 9 (not d3d9ex) and Multisampling off.";

	box:SetScript("OnClick", function(self)
		if self:GetChecked() then
			PlaySound("igMainMenuOptionCheckBoxOn");
		else
			PlaySound("igMainMenuOptionCheckBoxOff");
		end
		SetCVar(CVAR, self:GetChecked() and "1" or "0");
	end);

	local function Refresh()
		local value = Value();
		if value == nil then
			box:Hide();
		else
			box:Show();
			box:SetChecked(value == "1");
		end
	end
	panel:HookScript("OnShow", Refresh);
	Refresh();
end
