-- PlayerbotEPGP: what a raid item would cost you, on its tooltip.

local EPGP = PlayerbotEPGP
local asked = {}

local function add(tooltip, price)
	tooltip:AddDoubleLine("GP", string.format("%d  |cff999999(off-spec %d)|r", price.gp, price.offspec), 1, 0.82, 0, 1, 1, 1)
	if price.bis and EPGP.bisBonus > 0 then
		tooltip:AddLine(string.format("Best in slot for you: +%d%% priority", EPGP.bisBonus), 1, 0.5, 0)
	end
end

local function onItem(tooltip)
	if not EPGP.connected then return end
	local _, link = tooltip:GetItem()
	local item = link and tonumber(link:match("item:(%d+)"))
	if not item then return end
	local price = EPGP.prices[item]
	if price then
		add(tooltip, price)
	elseif price == nil and not asked[item] then
		local _, _, quality = GetItemInfo(item)
		if quality and quality >= 4 and quality <= 6 then
			asked[item] = GetTime()
			EPGP.Ask("PRICE", item)
		end
	end
end

local tooltips = { GameTooltip, ItemRefTooltip }
for _, tooltip in ipairs(tooltips) do
	tooltip:HookScript("OnTooltipSetItem", onItem)
end

-- The answer comes a moment after the tooltip: add it to the one still showing.
EPGP.listeners[#EPGP.listeners + 1] = function(what)
	if what ~= "PRICE" then return end
	for _, tooltip in ipairs(tooltips) do
		if tooltip:IsShown() then
			local _, link = tooltip:GetItem()
			local item = link and tonumber(link:match("item:(%d+)"))
			if item and asked[item] and EPGP.prices[item] then
				add(tooltip, EPGP.prices[item])
				tooltip:Show()
			end
		end
	end
	for item, at in pairs(asked) do
		if EPGP.prices[item] ~= nil or GetTime() - at > 10 then asked[item] = nil end
	end
end
