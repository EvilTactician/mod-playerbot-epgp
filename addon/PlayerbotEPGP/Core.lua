-- PlayerbotEPGP: the client half of mod-playerbot-epgp. Asks the server for the guild's EPGP ledger and
-- keeps it for whoever draws it: Rolls.lua and Tooltips.lua here, and DragonUI's guild window (the Raid
-- Standings, Loot Log and Raid Progress tabs).
--
-- Wire format: an addon whisper to yourself, "PBEPGP\t<COMMAND>:<field>:...". src/PlayerbotEPGPAddon.cpp
-- on the server lists every message.
--
-- Other addons read the PlayerbotEPGP table, call EPGP.Ask(...) for what they show, and add a function
-- to EPGP.listeners to hear about new data: listener(what), with what one of STATE, STANDINGS, EFFORT, GEAR,
-- LOG, BIDS, SUMMARY, RAIDS, BOSSES, BOSSLOOT, PRICE, CHANGED.

local PREFIX = "PBEPGP"
local HELLO_TRIES, HELLO_EVERY = 5, 4

PlayerbotEPGP = {
	connected = false,      -- the server answered, the module is on and you're in a guild
	officer = false,
	expansion = 0,          -- the one you're progressing in: 0 Classic, 1 The Burning Crusade, 2 Wrath
	approval = 1,           -- 0 off, 1 legendary or better, 2 epic or better
	bisBonus = 50, offspec = 25, start = 100, decay = 0,
	progression = false,    -- mod-individual-progression is on
	stage = 0,
	clock = 0,              -- server time minus time()
	standings = {},         -- [expansion] = { { name, class, category, raids, ep, gp, pr, item, itemTime } }, highest first
	effort = {}, gear = {}, -- [expansion .. name] = a member's EP and GP, line by line
	bids = {},              -- [loot id] = { { name, class, kind, guest, pr, effective } }
	summary = {},           -- [expansion] = who got the loot
	raids = {},             -- [expansion .. ":" .. size] = { killed, total, rows }
	bosses = {},            -- [map .. ":" .. difficulty .. ":" .. size] = rows
	bossLoot = {},          -- [encounter] = rows
	prices = {},            -- [item id] = { gp, offspec, bis } or false
	log = {},               -- the last page asked for: { expansion, map, name, rows, total }
	listeners = {},
	PLAYER = 0, ALTBOT = 1, RANDOM = 2,                         -- category
	MAIN = 0, BIS = 1, OFFSPEC = 2, ADJUSTMENT = 3,             -- kind of bid
	CLASSES = { "WARRIOR", "PALADIN", "HUNTER", "ROGUE", "PRIEST", "DEATHKNIGHT", "SHAMAN", "MAGE", "WARLOCK", [11] = "DRUID" },
}
local EPGP = PlayerbotEPGP
local pending = {}

function EPGP.Ask(...)
	SendAddonMessage(PREFIX, strjoin(":", ...), "WHISPER", UnitName("player"))
end

function EPGP.Tell(what)
	for _, listener in ipairs(EPGP.listeners) do
		listener(what)
	end
end

function EPGP.Now()
	return time() + EPGP.clock
end

function EPGP.ColoredName(name, class)
	local file = type(class) == "number" and EPGP.CLASSES[class] or class
	local color = file and RAID_CLASS_COLORS[file]
	if not color then return name end
	return string.format("|cff%02x%02x%02x%s|r", color.r * 255, color.g * 255, color.b * 255, name)
end

-- "main spec", "best in slot"... and its color, for a kind of bid.
function EPGP.KindText(kind)
	if kind == EPGP.BIS then return "Best in slot", 1, 0.5, 0 end
	if kind == EPGP.OFFSPEC then return "Off-spec", 0.6, 0.6, 0.6 end
	if kind == EPGP.ADJUSTMENT then return "Officer change", 0.6, 0.6, 0.6 end
	return "Main spec", 0.25, 1, 0.25
end

-- What was asked about a member, an item or a boss is stale once the ledger changed.
local function forget()
	wipe(EPGP.effort)
	wipe(EPGP.gear)
	wipe(EPGP.bids)
	wipe(EPGP.bossLoot)
end

-----------------------------------------
-- messages

-- The rows of a list arrive over several messages; the list's end hands them over.
local function collect(list, text, read)
	pending[list] = pending[list] or {}
	for row in text:gmatch("[^;]+") do
		pending[list][#pending[list] + 1] = read(strsplit(",", row))
	end
end

local function take(list)
	local rows = pending[list] or {}
	pending[list] = nil
	return rows
end

local function num(v) return tonumber(v) or 0 end

local function readBid(name, class, kind, guest, pr, effective)
	return { name = name, class = num(class), kind = num(kind), guest = guest == "1", pr = num(pr), effective = num(effective) }
end
EPGP.ReadBid = readBid

local handlers = {}

function handlers.H(text)
	local on, officer, expansion, approval, bis, offspec, start, progression, stage, decay, now, player, altbot, random = strsplit(":", text)
	EPGP.answered = true
	EPGP.connected = on == "1"
	EPGP.officer = officer == "1"
	EPGP.expansion, EPGP.approval, EPGP.stage = num(expansion), num(approval), num(stage)
	EPGP.bisBonus, EPGP.offspec, EPGP.start, EPGP.decay = num(bis), num(offspec), num(start), num(decay)
	EPGP.progression = progression == "1"
	-- How much of a raid's EP each kind of raider earns, in percent.
	EPGP.shares = player and { [EPGP.PLAYER] = num(player), [EPGP.ALTBOT] = num(altbot), [EPGP.RANDOM] = num(random) }
	EPGP.clock = num(now) - time()
	EPGP.Tell("STATE")
end

function handlers.CHG()
	forget()
	EPGP.Tell("CHANGED")
end

function handlers.SM(text)
	collect("SM", text, function(name, class, category, raids, ep, gp, pr, item, itemTime)
		return { name = name, class = num(class), category = num(category), raids = num(raids), ep = num(ep), gp = num(gp),
			pr = num(pr), item = num(item), itemTime = num(itemTime) }
	end)
end

function handlers.SE(text)
	local rows = take("SM")
	table.sort(rows, function(a, b)
		if a.ep * b.gp ~= b.ep * a.gp then return a.ep * b.gp > b.ep * a.gp end
		return a.name < b.name
	end)
	for place, row in ipairs(rows) do row.place = place end
	EPGP.standings[num(text)] = rows
	EPGP.Tell("STANDINGS")
end

function handlers.ET(text)
	local name, rest = strsplit(":", text, 2)
	collect("ET" .. name, rest, function(when, raid, bosses, firsts, attempts, boss, first, attempt, timed, officer)
		return { time = num(when), raid = raid, bosses = num(bosses), firsts = num(firsts), attempts = num(attempts), boss = num(boss),
			first = num(first), attempt = num(attempt), timed = num(timed), officer = num(officer) }
	end)
end

function handlers.EE(text)
	local name, earlier, raids, total = strsplit(":", text)
	EPGP.effort[name] = { rows = take("ET" .. name), earlier = num(earlier), earlierRaids = num(raids), total = num(total) }
	EPGP.Tell("EFFORT")
end

function handlers.GT(text)
	local name, rest = strsplit(":", text, 2)
	collect("GT" .. name, rest, function(item, gp, kind, when)
		return { item = num(item), gp = num(gp), kind = num(kind), time = num(when) }
	end)
end

function handlers.GE(text)
	local name, earlier, items, start, total = strsplit(":", text)
	EPGP.gear[name] = { rows = take("GT" .. name), earlier = num(earlier), earlierItems = num(items), start = num(start), total = num(total) }
	EPGP.Tell("GEAR")
end

function handlers.LM(text)
	collect("LM", text, function(id, when, winner, class, item, boss, raid, kind, gp, pr, bids)
		return { id = num(id), time = num(when), winner = winner, class = num(class), item = num(item), boss = boss, raid = raid,
			kind = num(kind), gp = num(gp), pr = num(pr), bids = num(bids) }
	end)
end

function handlers.LE(text)
	local offset, total = strsplit(":", text)
	local rows, log = take("LM"), EPGP.log
	if num(offset) == 0 then log.rows = {} end
	-- Two answers for the same page (a refresh in between) must not list it twice.
	for i, row in ipairs(rows) do (log.rows or {})[num(offset) + i] = row end
	log.total, log.asked = num(total), nil
	EPGP.Tell("LOG")
end

function handlers.BM(text)
	local id, rest = strsplit(":", text, 2)
	collect("BM" .. id, rest, readBid)
end

function handlers.BE(text)
	EPGP.bids[num(text)] = take("BM" .. text)
	EPGP.Tell("BIDS")
end

function handlers.SU(text)
	local groups, raid, when, items, bosses = strsplit(":", text)
	local s = { raid = raid ~= "" and raid or nil, time = num(when), items = num(items), bosses = num(bosses) }
	local category = 0
	for group in groups:gmatch("[^;]+") do
		local won, people = strsplit(",", group)
		s[category] = { items = num(won), people = num(people) }
		category = category + 1
	end
	EPGP.summary[EPGP.summaryAsked or EPGP.expansion] = s
	EPGP.Tell("SUMMARY")
end

function handlers.RM(text)
	collect("RM", text, function(map, difficulty, name, killed, total, finder, after)
		return { map = num(map), difficulty = num(difficulty), name = name, killed = num(killed), total = num(total), finder = num(finder),
			after = after ~= "" and after or nil }
	end)
end

function handlers.RE(text)
	local expansion, size, killed, total = strsplit(":", text)
	EPGP.raids[expansion .. ":" .. size] = { rows = take("RM"), killed = num(killed), total = num(total) }
	EPGP.Tell("RAIDS")
end

function handlers.OM(text)
	collect("OM", text, function(key, name, creature, first, last, kills, attempts)
		return { key = num(key), name = name, creature = num(creature), first = num(first), last = num(last), kills = num(kills), attempts = num(attempts) }
	end)
end

function handlers.OE(text)
	EPGP.bosses[text] = take("OM")
	EPGP.Tell("BOSSES")
end

function handlers.BL(text)
	local key, rest = strsplit(":", text, 2)
	collect("BL" .. key, rest, function(item, winner, class, when)
		return { item = num(item), winner = winner, class = num(class), time = num(when) }
	end)
end

function handlers.BX(text)
	EPGP.bossLoot[num(text)] = take("BL" .. text)
	EPGP.Tell("BOSSLOOT")
end

function handlers.P(text)
	local item, gp, offspec, bis = strsplit(":", text)
	EPGP.prices[num(item)] = num(gp) > 0 and { gp = num(gp), offspec = num(offspec), bis = bis == "1" } or false
	EPGP.Tell("PRICE")
end

EPGP.handlers = handlers

-----------------------------------------
-- asking

function EPGP.AskEffort(expansion, name)
	EPGP.Ask("EPTIP", expansion, name)
end

function EPGP.AskGear(expansion, name)
	EPGP.Ask("GPTIP", expansion, name)
end

function EPGP.AskSummary(expansion)
	EPGP.summaryAsked = expansion
	EPGP.Ask("SUM", expansion)
end

-- The first page, or with more the next 50.
function EPGP.AskLog(expansion, map, name, more)
	local log = EPGP.log
	if log.expansion ~= expansion or log.map ~= map or log.name ~= name then
		more, log.rows, log.total = nil, nil, nil
	end
	log.expansion, log.map, log.name = expansion, map, name
	local offset = more and log.rows and #log.rows or 0
	if more and (log.asked == offset or offset >= (log.total or 0)) then return end
	log.asked = offset
	EPGP.Ask("LOG", expansion, map or 0, name or "", offset)
end

-----------------------------------------
-- events

local frame = CreateFrame("Frame")
local tries, wait = 0, 0

local function hello()
	tries, wait = HELLO_TRIES, 1
	frame:Show()
end

-- A server without the module never answers, so it's asked only a few times.
frame:Hide()
frame:SetScript("OnUpdate", function(self, elapsed)
	wait = wait - elapsed
	if wait > 0 then return end
	if EPGP.answered or tries == 0 then
		self:Hide()
		return
	end
	tries, wait = tries - 1, HELLO_EVERY
	EPGP.Ask("HELLO")
end)

frame:RegisterEvent("ADDON_LOADED")
frame:RegisterEvent("PLAYER_ENTERING_WORLD")
frame:RegisterEvent("PLAYER_GUILD_UPDATE")
frame:RegisterEvent("ACTIVE_TALENT_GROUP_CHANGED")
frame:RegisterEvent("CHARACTER_POINTS_CHANGED")
frame:RegisterEvent("CHAT_MSG_ADDON")
frame:SetScript("OnEvent", function(_, event, prefix, message, _, sender)
	if event == "CHAT_MSG_ADDON" then
		if prefix ~= PREFIX or sender ~= UnitName("player") then return end
		local command, text = message:match("^(%u+):?(.*)$")
		local handler = command and handlers[command]
		if handler then handler(text) end
	elseif event == "ADDON_LOADED" then
		if prefix == "PlayerbotEPGP" then PlayerbotEPGPDB = PlayerbotEPGPDB or {} end
	elseif event == "PLAYER_GUILD_UPDATE" then
		if prefix and prefix ~= "player" then return end
		local guild = GetGuildInfo("player") or false
		if guild == EPGP.guild then return end
		EPGP.guild = guild
		wipe(EPGP.standings)
		forget()
		EPGP.answered = nil
		hello()
	elseif event == "PLAYER_ENTERING_WORLD" then
		EPGP.guild = GetGuildInfo("player") or false
		EPGP.answered = nil
		hello()
	else
		wipe(EPGP.prices)       -- best in slot goes by your spec
	end
end)
