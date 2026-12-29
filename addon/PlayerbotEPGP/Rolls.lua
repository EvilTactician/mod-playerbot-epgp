-- PlayerbotEPGP: the bids on every open roll, beside the game's roll windows, and the window in which the
-- raid leader approves a legendary. You bid with the game's own window: Need is main spec, Greed off-spec.
--
-- The game closes its window as soon as you choose; the list stays until the item is decided.

local EPGP = PlayerbotEPGP

local WIDTH = 270
local PAD = 8
local ICON = 26
local ROW_H = 14
local ROWS = 5              -- bidders listed before "+N more"
local KEEP_DECIDED = 15     -- seconds a decided item stays listed
local MANY = 4              -- with more items than this, those that don't need you shrink to one line
local LINE_H = 22
local STALE = 20            -- seconds past its time a roll is dropped if the server went quiet

local GREEN, BLUE, RED, ORANGE = "|cff40ff40", "|cff66bbff", "|cffff4040", "|cffff8000"

-- "Your priority: 4.45", as Need or as off-spec, which best in slot doesn't raise. Guests have none.
local function yourPriority(roll, offspec)
	if roll.cost == 0 then return end
	local bis = not offspec and roll.effective > roll.pr
	return string.format("%sYour priority: %.2f%s|r", GREEN, offspec and roll.pr or roll.effective, bis and " (best in slot)" or "")
end

local rolls, order = {}, {}     -- by the server's roll id; order oldest first
EPGP.rolls = rolls
local cards = {}
local holder, approval
local refresh, refreshApproval
local busy = false          -- many items at once: stays so until the list is empty, so nothing jumps open

local function me() return UnitName("player") end

-- An item this client hasn't seen is asked from the server; the windows fill in once it's there.
local probe, missing
local asked = {}
local function itemText(item)
	local name, link, quality, _, _, _, _, _, _, texture = GetItemInfo(item)
	if not name then
		missing = true
		if not asked[item] then
			asked[item] = true
			probe = probe or CreateFrame("GameTooltip", "PlayerbotEPGPItemProbe", UIParent, "GameTooltipTemplate")
			probe:SetOwner(UIParent, "ANCHOR_NONE")
			probe:SetHyperlink("item:" .. item)
		end
	end
	return name or "...", quality or 4, texture or GetItemIcon(item) or "Interface\\Icons\\INV_Misc_QuestionMark", link
end

-- For other roll trackers: whether the bids on this item are listed here.
function EPGP.IsRolling(item)
	for _, roll in pairs(rolls) do
		if roll.item == item then return true end
	end
	return false
end

-----------------------------------------
-- the list

local function text(parent, font, justify)
	local fs = parent:CreateFontString(nil, "OVERLAY", font or "GameFontHighlightSmall")
	fs:SetJustifyH(justify or "LEFT")
	return fs
end

local function backdrop(frame)
	frame:SetBackdrop({
		bgFile = "Interface\\Tooltips\\UI-Tooltip-Background", edgeFile = "Interface\\Tooltips\\UI-Tooltip-Border",
		edgeSize = 12, insets = { left = 3, right = 3, top = 3, bottom = 3 },
	})
	frame:SetBackdropColor(0, 0, 0, 0.85)
end

local function itemTooltip(self)
	if not self.item then return end
	GameTooltip:SetOwner(self, "ANCHOR_LEFT")
	GameTooltip:SetHyperlink("item:" .. self.item)
	GameTooltip:Show()
end

local function bidRow(parent)
	local row = CreateFrame("Frame", nil, parent)
	row:SetHeight(ROW_H)
	row.name = text(row)
	row.name:SetPoint("LEFT", row, "LEFT", 0, 0)
	row.kind = text(row, "GameFontDisableSmall")
	row.kind:SetPoint("LEFT", row, "LEFT", 96, 0)
	row.pr = text(row, nil, "RIGHT")
	row.pr:SetPoint("RIGHT", row, "RIGHT", 0, 0)
	return row
end

local function fillBid(row, bid)
	row.name:SetText((bid.name == me() and "> " or "") .. EPGP.ColoredName(bid.name, bid.class))
	if bid.kind == EPGP.BIS and EPGP.bisBonus > 0 then
		row.kind:SetText(string.format("|cffff8000best in slot, +%d%%|r", EPGP.bisBonus))
	elseif bid.kind == EPGP.OFFSPEC then
		row.kind:SetText("off-spec")
	elseif bid.guest then
		row.kind:SetText("not in the guild")
	else
		row.kind:SetText("upgrade")
	end
	row.pr:SetText(bid.guest and "-" or string.format("%.2f", bid.effective))
end

local function newCard()
	local card = CreateFrame("Frame", nil, holder)
	card:SetWidth(WIDTH)
	backdrop(card)
	card:EnableMouse(true)
	card:RegisterForDrag("LeftButton")
	card:SetScript("OnMouseDown", function(self) self.dragged = nil end)
	card:SetScript("OnDragStart", function(self)
		self.dragged = true
		holder:StartMoving()
	end)
	card:SetScript("OnMouseUp", function(self, button)
		local roll = rolls[self.id]
		if button ~= "LeftButton" or self.dragged or not roll or not self.canShrink then return end
		roll.open = not roll.open
		GameTooltip:Hide()
		refresh()
	end)
	card:SetScript("OnDragStop", function()
		holder:StopMovingOrSizing()
		local left, bottom = holder:GetLeft(), holder:GetBottom()
		PlayerbotEPGPDB.rolls = { left, bottom }
		holder:SetUserPlaced(false)
	end)
	card:SetScript("OnEnter", function(self)
		itemTooltip(self)
		if self.item and self.canShrink then
			GameTooltip:AddLine(self.line:IsShown() and "Click to see who wants it" or "Click to shrink to one line", 0, 1, 0)
			GameTooltip:Show()
		end
	end)
	card:SetScript("OnLeave", GameTooltip_Hide)
	-- The one-line version.
	card.line = CreateFrame("Frame", nil, card)
	card.line:SetAllPoints(card)
	card.line.icon = card.line:CreateTexture(nil, "ARTWORK")
	card.line.icon:SetWidth(14)
	card.line.icon:SetHeight(14)
	card.line.icon:SetPoint("LEFT", card.line, "LEFT", PAD, 0)
	card.line.state = text(card.line, nil, "RIGHT")
	card.line.state:SetPoint("RIGHT", card.line, "RIGHT", -PAD, 0)
	card.line.title = text(card.line, "GameFontNormalSmall")
	card.line.title:SetHeight(12)
	card.line.title:SetPoint("LEFT", card.line.icon, "RIGHT", 6, 0)
	card.line.title:SetPoint("RIGHT", card.line.state, "LEFT", -6, 0)

	-- The full version.
	local outer = card
	card = CreateFrame("Frame", nil, outer)
	card:SetAllPoints(outer)
	outer.full = card
	card.icon = card:CreateTexture(nil, "ARTWORK")
	card.icon:SetWidth(ICON)
	card.icon:SetHeight(ICON)
	card.icon:SetPoint("TOPLEFT", card, "TOPLEFT", PAD, -PAD)
	card.title = text(card, "GameFontNormal")
	card.title:SetPoint("TOPLEFT", card.icon, "TOPRIGHT", 6, 0)
	card.title:SetPoint("RIGHT", card, "RIGHT", -PAD, 0)
	card.title:SetHeight(13)
	card.cost = text(card)
	card.cost:SetPoint("TOPLEFT", card.title, "BOTTOMLEFT", 0, -2)
	card.place = text(card)
	card.place:SetPoint("TOPLEFT", card.cost, "BOTTOMLEFT", 0, -2)
	card.heading = text(card, "GameFontNormalSmall")
	card.heading:SetText("Want it")
	card.priority = text(card, "GameFontNormalSmall", "RIGHT")
	card.priority:SetText("Priority")
	card.rows = {}
	card.tie = text(card)
	card.tie:SetWidth(WIDTH - 2 * PAD)
	card.tie:SetText(ORANGE .. "Tied for priority, resorting to random pick.|r")
	card.foot = text(card, "GameFontDisableSmall")
	card.foot:SetWidth(WIDTH - 2 * PAD)
	return outer
end

-- "Still choosing: Vindicta, Nuying", or in a big raid the first few and "+37 more".
local function stillChoosing(roll)
	if roll.waiting == 0 then return end
	local more = roll.waiting - #roll.names
	return "Still choosing: " .. table.concat(roll.names, ", ") .. (more > 0 and string.format(" +%d more", more) or "")
end

-- "Nuying (raid leader)"
local function decider(name)
	if name == "" then return "an officer" end
	for i = 1, GetNumRaidMembers() do
		local member, rank = GetRaidRosterInfo(i)
		if member == name and rank == 2 then return name .. " (raid leader)" end
	end
	return name
end

local function footer(roll)
	if roll.winner then
		-- Someone else than the first in line: an officer's choice.
		local assigned = roll.bids[1] and roll.bids[1].name ~= roll.winner
		return string.format("|cffffd100%s %s|r%s.", roll.winner, assigned and "was assigned it" or "wins it", (roll.gp or 0) > 0 and (" for " .. roll.gp .. " GP") or "")
	elseif roll.decided then
		return roll.keeper and string.format("Nobody wanted it. Kept for %s.", decider(roll.keeper)) or "Nobody wanted it."
	elseif roll.approval then
		return roll.approver == me() and (roll.queued and "Everyone has chosen. Next in line for you to approve." or "Everyone has chosen. Waiting for you to approve.")
			or string.format("Everyone has chosen. Waiting for %s to approve.", decider(roll.approver))
	end
	return stillChoosing(roll)
end

-- Nothing for you to do with it: you've chosen, it's in line for approval, or it's decided.
local function canShrink(roll)
	return busy and (roll.decided or roll.queued or (roll.chosen and not roll.approval)) and true or false
end

-- Who gets it, or who would.
local function lineState(roll)
	local first = roll.bids[1]
	if roll.winner then return "|cffffd100" .. roll.winner .. "|r" end
	if roll.decided then return "|cff999999" .. (roll.keeper and "kept for " .. roll.keeper or "nobody") .. "|r" end
	if not first then return "|cff999999nobody yet|r" end
	return EPGP.ColoredName(first.name, first.class) .. (first.guest and "" or string.format(" %.2f", first.effective)) .. (roll.tied and ORANGE .. " tied|r" or "")
end

-- Journal: Gear Guide's upgrade arrow, when you have that addon; it keeps the arrow current by itself. Only in the
-- list: in the approval window it would look like advice on who should get the item.
local function upgradeArrow(frame, roll, link, size)
	local gearGuide = _G.JournalGearGuide
	if type(gearGuide) == "table" and type(gearGuide.IconArrow) == "function" then
		gearGuide.IconArrow(frame, frame.icon, roll.usable and link or nil, size)
	end
end

local function fillLine(card, roll)
	local name, quality, texture, link = itemText(roll.item)
	local r, g, b = GetItemQualityColor(quality)
	card:SetBackdropBorderColor(r, g, b, 0.9)
	card.line.icon:SetTexture(texture)
	upgradeArrow(card.line, roll, link, 10)
	card.line.state:SetText(lineState(roll))
	card.line.title:SetText(name)
	card.line.title:SetTextColor(r, g, b)
	card:SetHeight(LINE_H)
end

local function fillCard(outer, roll)
	local card = outer.full
	local name, quality, texture, link = itemText(roll.item)
	local r, g, b = GetItemQualityColor(quality)
	card.icon:SetTexture(texture)
	upgradeArrow(card, roll, link)
	card.title:SetText(name)
	card.title:SetTextColor(r, g, b)
	outer:SetBackdropBorderColor(r, g, b, 0.9)

	local mine
	for _, bid in ipairs(roll.bids) do
		if bid.name == me() then mine = bid end
	end
	local open = not (roll.decided or roll.approval or mine or roll.chosen)
	local cost = ""
	if roll.cost > 0 then
		cost = BLUE .. string.format("Costs %d GP|r", mine and mine.kind == EPGP.OFFSPEC and roll.offspec or roll.cost)
		if open then cost = cost .. string.format(" |cff999999(%d off-spec)|r", roll.offspec) end
	end
	card.cost:SetText(cost)
	card.place:SetText(open and (roll.usable and yourPriority(roll) or not roll.usable and RED .. "Your class can't use it|r") or "")

	local y = PAD + ICON + 6 + (open and ROW_H or 0)
	local shown = math.min(#roll.bids, ROWS)
	-- Your own bid is always listed, in place of the last one when it's further down.
	local list = {}
	for i = 1, shown do list[i] = roll.bids[i] end
	if mine and shown == ROWS then
		local found
		for i = 1, shown do found = found or list[i] == mine end
		if not found then list[ROWS] = mine end
	end
	if shown > 0 then card.heading:Show() card.priority:Show() else card.heading:Hide() card.priority:Hide() end
	if shown > 0 then
		card.heading:SetPoint("TOPLEFT", card, "TOPLEFT", PAD, -y)
		card.priority:SetPoint("TOPRIGHT", card, "TOPRIGHT", -PAD, -y)
		y = y + ROW_H
	end
	for i, bid in ipairs(list) do
		local row = card.rows[i] or bidRow(card)
		card.rows[i] = row
		row:SetPoint("TOPLEFT", card, "TOPLEFT", PAD, -y)
		row:SetPoint("RIGHT", card, "RIGHT", -PAD, 0)
		fillBid(row, bid)
		row:Show()
		y = y + ROW_H
	end
	for i = #list + 1, #card.rows do card.rows[i]:Hide() end

	-- Not when the raid leader gave it to someone else.
	if roll.tied and not (roll.decided and roll.winner ~= roll.bids[1].name) then
		card.tie:SetPoint("TOPLEFT", card, "TOPLEFT", PAD, -(y + 3))
		card.tie:Show()
		y = y + 3 + card.tie:GetStringHeight()
	else
		card.tie:Hide()
	end

	local foot = footer(roll) or ""
	if roll.total > shown then
		foot = string.format("+%d more want it. ", roll.total - shown) .. foot
	end
	card.foot:SetText(foot)
	card.foot:ClearAllPoints()
	card.foot:SetPoint("TOPLEFT", card, "TOPLEFT", PAD, -(y + 3))
	if foot ~= "" then y = y + 3 + card.foot:GetStringHeight() end
	outer:SetHeight(y + PAD)
end

local function anchorHolder()
	local saved = PlayerbotEPGPDB and PlayerbotEPGPDB.rolls
	holder:ClearAllPoints()
	if saved then
		holder:SetPoint("BOTTOMLEFT", UIParent, "BOTTOMLEFT", saved[1], saved[2])
		return
	end
	local anchor = _G.DragonUI_LootRollAnchor or _G.GroupLootFrame1
	if anchor then
		holder:SetPoint("BOTTOMLEFT", anchor, "BOTTOMRIGHT", 12, 0)
	else
		holder:SetPoint("BOTTOM", UIParent, "BOTTOM", 280, 220)
	end
end

-- Oldest at the bottom, growing upwards like the game's roll windows, with a second column when it gets tall.
refresh = function()
	if #order == 0 then
		busy = false
		holder:Hide()
		return
	end
	busy = busy or #order > MANY
	if not holder:IsShown() then
		anchorHolder()
		holder:Show()
	end
	local most = UIParent:GetHeight() * 0.55
	-- To the left when there's no room on the right.
	local step = WIDTH + 4
	if (holder:GetLeft() or 0) + WIDTH + step > UIParent:GetWidth() then step = -step end
	local height, tallest, column = 0, 0, 0
	for i, id in ipairs(order) do
		local card, roll = cards[i] or newCard(), rolls[id]
		cards[i] = card
		card.id, card.item, card.canShrink = id, roll.item, canShrink(roll)
		if card.canShrink and not roll.open then
			card.full:Hide()
			card.line:Show()
			fillLine(card, roll)
		else
			card.line:Hide()
			card.full:Show()
			fillCard(card, roll)
		end
		if busy and height > 0 and height + card:GetHeight() > most then
			height, column = 0, column + 1
		end
		card:ClearAllPoints()
		card:SetPoint("BOTTOMLEFT", holder, "BOTTOMLEFT", column * step, height)
		card:Show()
		height = height + card:GetHeight() + 4
		tallest = math.max(tallest, height)
	end
	for i = #order + 1, #cards do
		cards[i].item = nil
		cards[i]:Hide()
	end
	holder:SetHeight(math.max(1, tallest))
end

local function drop(id)
	rolls[id] = nil
	for i, other in ipairs(order) do
		if other == id then
			table.remove(order, i)
			break
		end
	end
end

holder = CreateFrame("Frame", "PlayerbotEPGPRolls", UIParent)
holder:SetWidth(WIDTH)
holder:SetHeight(1)
holder:SetFrameStrata("DIALOG")
holder:SetMovable(true)
holder:SetClampedToScreen(true)
holder:Hide()

-- Runs only while something is listed.
local tick = 0
holder:SetScript("OnUpdate", function(_, elapsed)
	tick = tick + elapsed
	if tick < 0.5 then return end
	tick = 0
	local now, changed = GetTime(), false
	for i = #order, 1, -1 do
		local roll = rolls[order[i]]
		if (roll.decided and now - roll.decided > KEEP_DECIDED) or (not roll.decided and now > roll.ends + STALE) then
			drop(order[i])
			changed = true
		end
	end
	if changed or missing then
		missing = nil
		refresh()
	end
	refreshApproval()
end)

-----------------------------------------
-- approval

-- By its top edge: its height depends on how many want the item.
local function anchorApproval(f)
	local saved = PlayerbotEPGPDB and PlayerbotEPGPDB.approval
	f:ClearAllPoints()
	if saved then
		f:SetPoint("TOPLEFT", UIParent, "BOTTOMLEFT", saved[1], saved[2])
	else
		f:SetPoint("CENTER", UIParent, "CENTER", 0, 160)
	end
end

local function buildApproval()
	local f = CreateFrame("Frame", "PlayerbotEPGPApproval", UIParent)
	f:SetWidth(360)
	anchorApproval(f)
	f:SetFrameStrata("DIALOG")
	backdrop(f)
	f:EnableMouse(true)
	f:SetMovable(true)
	f:SetClampedToScreen(true)
	f:RegisterForDrag("LeftButton")
	f:SetScript("OnDragStart", f.StartMoving)
	f:SetScript("OnDragStop", function()
		f:StopMovingOrSizing()
		PlayerbotEPGPDB.approval = { f:GetLeft(), f:GetTop() }
		f:SetUserPlaced(false)
		anchorApproval(f)
	end)

	f.head = text(f, "GameFontNormalLarge")
	f.head:SetPoint("TOP", f, "TOP", 0, -14)
	f.head:SetText("Who should get this?")

	local item = CreateFrame("Frame", nil, f)
	item:SetPoint("TOPLEFT", f, "TOPLEFT", 16, -42)
	item:SetPoint("RIGHT", f, "RIGHT", -16, 0)
	item:SetHeight(36)
	item:EnableMouse(true)
	item:SetScript("OnEnter", itemTooltip)
	item:SetScript("OnLeave", GameTooltip_Hide)
	f.itemFrame = item
	f.icon = item:CreateTexture(nil, "ARTWORK")
	f.icon:SetWidth(36)
	f.icon:SetHeight(36)
	f.icon:SetPoint("LEFT", item, "LEFT", 0, 0)
	f.name = text(item, "GameFontNormal")
	f.name:SetPoint("LEFT", f.icon, "RIGHT", 8, 0)
	f.name:SetPoint("RIGHT", item, "RIGHT", 0, 0)

	f.wants = text(f, "GameFontNormalSmall")
	f.wants:SetPoint("TOPLEFT", item, "BOTTOMLEFT", 0, -10)
	f.wants:SetText("Wants it")
	local priority = text(f, "GameFontNormalSmall", "RIGHT")
	priority:SetPoint("TOPRIGHT", item, "BOTTOMRIGHT", 0, -10)
	priority:SetText("Priority")
	f.rows = {}

	f.note = text(f)
	f.note:SetWidth(328)
	f.give = CreateFrame("Button", nil, f, "UIPanelButtonTemplate")
	f.give:SetWidth(160)
	f.give:SetHeight(24)
	f.give:SetPoint("BOTTOMLEFT", f, "BOTTOMLEFT", 14, 14)
	f.give:SetScript("OnClick", function()
		if f.id and f.chosen then EPGP.Ask("GIVE", f.id, f.chosen) end
	end)
	f.leave = CreateFrame("Button", nil, f, "UIPanelButtonTemplate")
	f.leave:SetWidth(160)
	f.leave:SetHeight(24)
	f.leave:SetPoint("BOTTOMRIGHT", f, "BOTTOMRIGHT", -14, 14)
	f.leave:SetText("Leave on corpse")
	f.leave:SetScript("OnClick", function()
		if f.id then EPGP.Ask("LEAVE", f.id) end
	end)
	f.leave:SetScript("OnEnter", function(self)
		GameTooltip:SetOwner(self, "ANCHOR_TOP")
		GameTooltip:SetText("Leave on corpse")
		GameTooltip:AddLine("Only you can pick it up. Once looted, it can be traded to the others for two hours.", 1, 1, 1, true)
		GameTooltip:Show()
	end)
	f.leave:SetScript("OnLeave", GameTooltip_Hide)
	-- DragonUI's button art, when it's there.
	local dragon = _G.DragonUI
	if type(dragon) == "table" and dragon.SkinRedButton then
		dragon.SkinRedButton(f.give)
		dragon.SkinRedButton(f.leave)
	end
	f:Hide()
	return f
end

local function approvalRow(f, i)
	local row = f.rows[i]
	if row then return row end
	row = CreateFrame("Button", nil, f)
	row:SetHeight(18)
	row:SetPoint("TOPLEFT", f.wants, "BOTTOMLEFT", 0, -4 - (i - 1) * 18)
	row:SetPoint("RIGHT", f, "RIGHT", -16, 0)
	row:SetHighlightTexture("Interface\\QuestFrame\\UI-QuestTitleHighlight", "ADD")
	row.picked = row:CreateTexture(nil, "BACKGROUND")
	row.picked:SetAllPoints(row)
	row.picked:SetTexture(1, 0.82, 0, 0.2)
	row.name = text(row)
	row.name:SetPoint("LEFT", row, "LEFT", 4, 0)
	row.kind = text(row, "GameFontDisableSmall")
	row.kind:SetPoint("LEFT", row, "LEFT", 130, 0)
	row.pr = text(row, nil, "RIGHT")
	row.pr:SetPoint("RIGHT", row, "RIGHT", -4, 0)
	row:SetScript("OnClick", function(self)
		f.chosen = self.bidder
		refreshApproval()
	end)
	f.rows[i] = row
	return row
end

refreshApproval = function()
	local id
	local inLine = 0
	for _, other in ipairs(order) do
		local roll = rolls[other]
		if roll.approval and not roll.decided and roll.approver == me() and roll.canDecide then
			if roll.queued then
				inLine = inLine + 1
			else
				id = id or other
			end
		end
	end
	if not id then
		if approval then approval:Hide() end
		return
	end
	approval = approval or buildApproval()
	local f, roll = approval, rolls[id]
	if f.id ~= id then f.id, f.chosen = id, nil end

	local name, quality, texture = itemText(roll.item)
	f.itemFrame.item = roll.item
	f.icon:SetTexture(texture)
	f.name:SetText(name)
	f.name:SetTextColor(GetItemQualityColor(quality))
	f:SetBackdropBorderColor(GetItemQualityColor(quality))

	local first = roll.bids[1] and roll.bids[1].name
	local still
	for _, bid in ipairs(roll.bids) do still = still or bid.name == f.chosen end
	if not still then f.chosen = first end
	for i, bid in ipairs(roll.bids) do
		local row = approvalRow(f, i)
		row.bidder = bid.name
		fillBid(row, bid)
		row.name:SetText(EPGP.ColoredName(bid.name, bid.class))
		if bid.name == f.chosen then row.picked:Show() else row.picked:Hide() end
		row:Show()
	end
	for i = #roll.bids + 1, #f.rows do f.rows[i]:Hide() end

	local left = math.max(0, math.floor(roll.ends - GetTime()))
	f.note:ClearAllPoints()
	f.note:SetPoint("TOPLEFT", f.wants, "BOTTOMLEFT", 0, -12 - #roll.bids * 18)
	f.note:SetText(string.format("Waiting for your decision. After %d:%02d it goes to %s, who %s.%s",
		math.floor(left / 60), left % 60, first or "nobody",
		roll.tied and "tied for the highest priority and was picked at random" or "has the highest priority",
		inLine > 0 and string.format("\n|cffffd100%d more %s after this one, each with its own time.|r", inLine, inLine == 1 and "item" or "items") or ""))
	f.give:SetText("Give to " .. (f.chosen or ""))
	f:SetHeight(42 + 36 + 10 + 12 + 12 + #roll.bids * 18 + f.note:GetStringHeight() + 14 + 24 + 14)
	if not f:IsShown() then
		PlaySound("ReadyCheck")
		f:Show()
	end
end

-----------------------------------------
-- messages

local incoming = {}

function EPGP.handlers.ROLL(message)
	local id, item, _, state, left, cost, offspec, usable, waiting, names, approver, can, pr, effective = strsplit(":", message)
	id = tonumber(id)
	local roll = rolls[id]
	if not roll then
		roll = { bids = {}, total = 0 }
		rolls[id] = roll
		order[#order + 1] = id
	end
	roll.item, roll.cost, roll.offspec = tonumber(item), tonumber(cost), tonumber(offspec)
	roll.usable, roll.pr, roll.effective = usable ~= "0", tonumber(pr) or 0, tonumber(effective) or 0
	roll.approval, roll.approver, roll.canDecide = state ~= "O", approver, can == "1"
	-- In line behind the item being decided: its time hasn't started.
	roll.queued = state == "Q"
	roll.ends = roll.queued and math.huge or GetTime() + (tonumber(left) or 0)
	roll.waiting, roll.names = tonumber(waiting) or 0, {}
	for name in names:gmatch("[^,]+") do roll.names[#roll.names + 1] = name end
	incoming[id] = {}
end

function EPGP.handlers.BID(message)
	local id, rest = strsplit(":", message, 2)
	id = tonumber(id)
	if not incoming[id] then return end
	for row in rest:gmatch("[^;]+") do
		incoming[id][#incoming[id] + 1] = EPGP.ReadBid(strsplit(",", row))
	end
end

function EPGP.handlers.BEND(message)
	local id, total, tied = strsplit(":", message)
	id = tonumber(id)
	if not rolls[id] then return end
	local roll = rolls[id]
	roll.bids, roll.total = incoming[id] or {}, tonumber(total) or 0
	roll.tied = tied == "1" and #roll.bids > 1
	incoming[id] = nil
	refresh()
	refreshApproval()
end

-- For the winner only: a coin for the GP, and what it cost.
local function celebrate(roll)
	local name, quality = itemText(roll.item)
	local _, _, _, color = GetItemQualityColor(quality)
	PlaySound("LOOTWINDOWCOINSOUND")
	RaidNotice_AddMessage(RaidWarningFrame, string.format("You won %s%s|r%s", color or "|cffffffff", name, (roll.gp or 0) > 0 and " for " .. roll.gp .. " GP" or ""), ChatTypeInfo["RAID_WARNING"])
end

function EPGP.handlers.WON(message)
	local id, _, winner, _, gp, _, _, keeper = strsplit(":", message)
	local roll = rolls[tonumber(id)]
	if not roll then return end
	local before = roll.decided
	roll.decided = GetTime()
	roll.winner = winner ~= "" and winner or nil
	roll.gp = tonumber(gp)
	roll.keeper = keeper and keeper ~= "" and keeper or nil
	roll.waiting = 0
	if roll.winner == me() and not before then celebrate(roll) end
	refresh()
	refreshApproval()
end

function EPGP.handlers.GONE(message)
	drop(tonumber(message))
	refresh()
	refreshApproval()
end

-- Once you passed, where Need would have put you is no longer of interest.
hooksecurefunc("RollOnLoot", function(rollID)
	local link = GetLootRollItemLink(rollID)
	local item = link and tonumber(link:match("item:(%d+)"))
	for _, id in ipairs(order) do
		local roll = rolls[id]
		if roll.item == item and not roll.chosen then
			roll.chosen = true
			refresh()
			return
		end
	end
end)

-----------------------------------------
-- the loot window: in the way of all this, so it closes by itself once all that's left in it is being
-- rolled for. Only the opening that started the rolls: open the corpse again and it stays open.

local gameRolls = {}        -- the game's own rolls that are running: id = item
local lastRoll, opened = 0, 0
local watch = CreateFrame("Frame")
watch:Hide()

local function allRolling()
	local ours = false
	for slot = 1, GetNumLootItems() do
		if LootSlotIsCoin(slot) then return false end
		if LootSlotIsItem(slot) then
			local link = GetLootSlotLink(slot)
			local item = link and tonumber(link:match("item:(%d+)"))
			local found
			for _, roll in pairs(rolls) do
				if roll.item == item and not roll.decided then found, ours = true, true end
			end
			for _, other in pairs(gameRolls) do found = found or other == item end
			if not found then return false end
		end
	end
	return ours
end

watch:SetScript("OnEvent", function(self, event, id)
	if event == "START_LOOT_ROLL" then
		local link = GetLootRollItemLink(id)
		gameRolls[id] = link and tonumber(link:match("item:(%d+)"))
		lastRoll = GetTime()
	elseif event == "CANCEL_LOOT_ROLL" then
		gameRolls[id] = nil
	elseif event == "LOOT_OPENED" then
		opened = GetTime()
	elseif event == "LOOT_CLOSED" then
		opened = 0
		self:Hide()
	end
	if opened > 0 and math.abs(opened - lastRoll) < 2 then self:Show() end
end)
for _, event in ipairs({ "START_LOOT_ROLL", "CANCEL_LOOT_ROLL", "LOOT_OPENED", "LOOT_CLOSED" }) do watch:RegisterEvent(event) end

local wait = 0
watch:SetScript("OnUpdate", function(self, elapsed)
	wait = wait + elapsed
	if wait < 0.5 then return end
	wait = 0
	if EPGP.connected and allRolling() then
		self:Hide()
		CloseLoot()
	end
end)

-----------------------------------------
-- the roll windows' buttons

local PASS, NEED_ROLL, GREED_ROLL, DISENCHANT_ROLL = 0, 1, 2, 3

local function rollOf(rollID)
	local link = rollID and GetLootRollItemLink(rollID)
	local item = link and tonumber(link:match("item:(%d+)"))
	for _, id in ipairs(order) do
		if item and rolls[id].item == item and not rolls[id].decided then return rolls[id] end
	end
end

-- What a choice means here, on the button's own tooltip: its owner is set. Also for DragonUI's extra rolls.
-- Returns whether the item is ours to explain.
function EPGP.RollTooltip(rollID, choice)
	local roll = rollOf(rollID)
	if not roll then return false end
	local guest = roll.cost == 0
	local function line(words) GameTooltip:AddLine(words, 1, 1, 1, true) end
	-- Your priority and the price, for guild members.
	local function terms(offspec)
		local priority = yourPriority(roll, offspec)
		if not priority then return end
		GameTooltip:AddLine(priority)
		GameTooltip:AddLine(string.format("%sCosts %d GP if you win.|r", BLUE, offspec and roll.offspec or roll.cost))
	end
	if choice == NEED_ROLL then
		GameTooltip:SetText("Need: main spec")
		if not roll.usable then
			GameTooltip:AddLine("Your class can't use this item.", 1, 0.25, 0.25, true)
		elseif guest then
			line("You're not in the guild, so you only win if no member wants it for their main spec.")
		else
			line("The highest priority wins. No dice are rolled.")
			terms(false)
		end
	elseif choice == GREED_ROLL then
		GameTooltip:SetText("Greed: off-spec")
		line("You only win if nobody wants it for their main spec. Then the highest priority wins.")
		terms(true)
	elseif choice == DISENCHANT_ROLL then
		GameTooltip:SetText("Disenchant")
		line("Only if nobody wants the item. Costs no GP.")
	elseif choice == PASS then
		GameTooltip:SetText("Pass")
		line("You don't want it. Costs no GP.")
	end
	GameTooltip:Show()
	return true
end

for i = 1, NUM_GROUP_LOOT_FRAMES or 4 do
	local name = "GroupLootFrame" .. i
	for suffix, choice in pairs({ RollButton = NEED_ROLL, GreedButton = GREED_ROLL, DisenchantButton = DISENCHANT_ROLL, PassButton = PASS }) do
		local button = _G[name .. suffix]
		if button then
			button:HookScript("OnEnter", function(self)
				local frame = _G[name]
				if not rollOf(frame.rollID) then return end
				GameTooltip:SetOwner(self, "ANCHOR_RIGHT")
				EPGP.RollTooltip(frame.rollID, choice)
			end)
		end
	end
end

-----------------------------------------
-- /epgp

-- Made-up rolls, to see and place the list and the approval window without a raid.
local DEMO = 7
local function demo()
	local names = { "Tazra", "Gabrina", "Kalthor", "Gorgrok", "Kurushi", "Moorna", "Xawi" }
	EPGP.handlers.ROLL("1:17063:0:O:45:69:17:1:34:Vindicta,Nuying,Malakor::0:4.45:4.45")
	EPGP.handlers.BID("1:Tazra,3,1,0,11.80,17.70;Gabrina,4,0,0,4.75,4.75")
	EPGP.handlers.BEND("1:2")
	local rows = {}
	for i, name in ipairs(names) do
		rows[i] = string.format("%s,%d,%d,0,%.2f,%.2f", name, i, i == 1 and 1 or 0, 12 - i, (12 - i) * (i == 1 and 1.5 or 1))
	end
	EPGP.handlers.ROLL("2:18563:0:A:105:218:55:1:0::" .. me() .. ":1:4.45:4.45")
	EPGP.handlers.BID("2:" .. table.concat(rows, ";"))
	EPGP.handlers.BEND("2:7")
	for id, item in ipairs({ 17106, 17107, 18814, 17076, 18816 }) do
		id = id + 2
		EPGP.handlers.ROLL(id .. ":" .. item .. ":0:Q:0:100:25:1:0::" .. me() .. ":1:4.45:4.45")
		EPGP.handlers.BID(string.format("%d:%s,%d,0,0,%.2f,%.2f;%s,%d,0,0,4.75,4.75", id, names[id - 2], id, 9 - id / 2, 9 - id / 2, names[id - 1], id - 1))
		EPGP.handlers.BEND(id .. ":2")
	end
end

SLASH_PLAYERBOTEPGP1 = "/epgp"
SlashCmdList.PLAYERBOTEPGP = function(message)
	message = strtrim(message or ""):lower()
	if message == "test" then
		if rolls[1] or rolls[2] then
			for id = 1, DEMO do drop(id) end
			refresh()
			refreshApproval()
		else
			demo()
		end
	elseif message == "reset" then
		PlayerbotEPGPDB.rolls, PlayerbotEPGPDB.approval = nil, nil
		anchorHolder()
		if approval then anchorApproval(approval) end
	else
		DEFAULT_CHAT_FRAME:AddMessage("|cffffd100[EPGP]|r " .. (EPGP.connected and "Connected." or "The server hasn't answered: mod-playerbot-epgp is off or missing, or you're not in a guild."))
		DEFAULT_CHAT_FRAME:AddMessage("/epgp test shows an example of the bid list and the approval window, and hides it again. Drag either to move it.")
		DEFAULT_CHAT_FRAME:AddMessage("/epgp reset puts both back where they were.")
	end
end
