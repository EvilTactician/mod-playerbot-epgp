/*
 * mod-playerbot-epgp: the PlayerbotEPGP addon's messages, the configuration, and the scripts that load,
 * update and clean up.
 *
 * Addon wire format, both directions: an addon whisper to yourself, "PBEPGP\t<COMMAND>:...". Nothing is
 * sent unless the addon said HELLO; lists only when a window asks. Expansions are 0-2, sizes 0 (10) or
 * 1 (25), kinds as BidKind and categories as Category in PlayerbotEPGP.h, times unix seconds.
 *
 *   client -> server                       server -> client
 *   HELLO                                  H:<enabled>:<officer>:<expansion>:<approval>:<best in slot %>:<off-spec %>
 *                                            :<starting GP>:<progression>:<stage>:<decay %>:<server time>
 *   STAND:<expansion>                      SM:<name>,<class>,<category>,<raids>,<ep>,<gp>,<pr>,<item>,<time>;...  SE:<expansion>
 *   EPTIP:<expansion>:<name>               ET:<name>:<time>,<raid>,<bosses>,<firsts>,<attempts>,<boss ep>,<first ep>,<attempt ep>
 *                                            ,<time ep>,<officer ep>;...  EE:<name>:<earlier ep>:<earlier raids>:<total>
 *   GPTIP:<expansion>:<name>               GT:<name>:<item>,<gp>,<kind>,<time>;...  GE:<name>:<earlier gp>:<earlier items>:<starting>:<total>
 *   LOG:<expansion>:<raid map>:<name>:<offset>
 *                                          LM:<id>,<time>,<winner>,<class>,<item>,<boss>,<raid>,<kind>,<gp>,<pr>,<bids>;...
 *                                            LE:<offset>:<total>
 *   BIDS:<id>                              BM:<id>:<name>,<class>,<kind>,<guest>,<pr>,<with bonus>;...  BE:<id>
 *   SUM:<expansion>                        SU:<items>,<people>;<items>,<people>;<items>,<people>:<last raid>:<time>:<items>:<bosses>
 *   RAIDS:<expansion>:<size>               RM:<map>,<difficulty>,<name>,<killed>,<bosses>,<dungeon finder id>
 *                                            ,<opens after, if locked: a raid, or AQ for the gates>;...
 *                                            RE:<expansion>:<size>:<killed>:<bosses>
 *   BOSSES:<map>:<difficulty>:<size>       OM:<key>,<name>,<creature>,<first kill>,<last kill>,<kills>,<attempts>;...
 *                                            OE:<map>:<difficulty>:<size>
 *   BOSSLOOT:<map>:<difficulty>:<key>      BL:<key>:<item>,<winner>,<class>,<time>;...  BX:<key>
 *   MODEL:<creature>                       (the client's own creature record, so it can show the model)
 *   PRICE:<item>                           P:<item>:<gp>:<off-spec gp>:<your best in slot>
 *   GIVE:<roll>:<name>, LEAVE:<roll>       officers, see PlayerbotEPGPLoot.cpp for the ROLL messages
 *   APPROVAL:<0-2>, EP:<expansion>:<name>:<amount>, GP:<expansion>:<name>:<amount>, UNDO:<expansion>:<name>,
 *   RESET:<expansion>:<name>, COST:<id>:<gp>, OFFSPEC:<id>, MOVE:<id>:<name>:<gp>       officers
 *                                          CHG    something a window may be showing changed
 *
 * Released under the MIT License.
 */

#include "PlayerbotEPGP.h"
#include "AiFactory.h"
#include "CharacterCache.h"
#include "Chat.h"
#include "Config.h"
#include "DBCStores.h"
#include "GameTime.h"
#include "Guild.h"
#include "GuildMgr.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Playerbots.h"
#include "RandomPlayerbotMgr.h"
#include "ScriptMgr.h"
#include "StringConvert.h"
#include "StringFormat.h"
#include "Tokenize.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include <algorithm>
#include <cmath>
#include <set>
#include <unordered_set>

namespace PlayerbotEPGP
{
    std::atomic<bool> Enabled{ false };

    namespace
    {
        constexpr std::size_t MAX_PAYLOAD = 240;
        constexpr uint32 NOTIFY_INTERVAL_MS = 2 * IN_MILLISECONDS;
        constexpr uint32 DECAY_CHECK_MS = 60 * IN_MILLISECONDS;
        constexpr uint32 REQUESTS = 30;                 // per player in REQUEST_WINDOW
        constexpr Milliseconds REQUEST_WINDOW = 3s;
        constexpr int32 MAX_CHANGE = 100000;

        Config config;
        std::unordered_set<ObjectGuid> addonPlayers;
        std::set<uint32> changedGuilds;
        struct Window { Milliseconds start{ 0 }; uint32 count = 0; };
        std::unordered_map<ObjectGuid, Window> requests;

        // Bot sessions: IsHeadless() on current playerbots cores, IsBot() on older ones.
        template <typename Session>
        bool IsBotSession(Session* session)
        {
            if constexpr (requires { session->IsHeadless(); })
                return session->IsHeadless();
            else if constexpr (requires { session->IsBot(); })
                return session->IsBot();
            else
                return false;
        }

        template <typename T>
        T Number(std::vector<std::string_view> const& f, std::size_t i, T fallback = T(0))
        {
            return i < f.size() ? Acore::StringTo<T>(f[i]).value_or(fallback) : fallback;
        }

        std::string MapName(uint32 mapId, LocaleConstant locale)
        {
            MapEntry const* map = mapId ? sMapStore.LookupEntry(mapId) : nullptr;
            return map ? Clean(map->name[locale]) : "";
        }

        // A character of the player's guild by name, 0 when there's none.
        ObjectGuid::LowType MemberNamed(Player* player, std::string_view name)
        {
            CharacterCacheEntry const* entry = sCharacterCache->GetCharacterCacheByName(std::string(name));
            return entry && entry->GuildId == player->GetGuildId() ? entry->Guid.GetCounter() : 0;
        }

        void SendHello(Player* player)
        {
            uint32 const guildId = player->GetGuildId();
            bool const on = config.enabled && guildId;
            auto share = [](Category category) { return std::lround(config.multiplier[category] * 100.0f); };
            SendAddon(player, Acore::StringFormat("H:{}:{}:{}:{}:{}:{}:{}:{}:{}:{}:{}:{}:{}:{}", on ? 1 : 0, on && IsOfficer(player) ? 1 : 0,
                CurrentExpansion(player), on ? GetGuildData(guildId).approval : 0, config.bisPercent, config.offspecPercent, config.baseGP,
                HasProgression() ? 1 : 0, GetStage(player), config.decayPercent, GameTime::GetGameTime().count(),
                share(CATEGORY_PLAYER), share(CATEGORY_ALTBOT), share(CATEGORY_RANDOM)));
        }

        void SendStandings(Player* player, uint8 expansion)
        {
            Ledger const& ledger = GetGuildData(player->GetGuildId()).ledgers[expansion];
            std::unordered_map<ObjectGuid::LowType, LootEntry const*> last;
            for (LootEntry const& l : ledger.loot)
                if (l.item)
                    last.try_emplace(l.winner, &l);

            std::vector<std::string> rows;
            for (auto const& [guid, m] : ledger.members)
            {
                CharacterCacheEntry const* entry = sCharacterCache->GetCharacterCacheByGuid(ObjectGuid::Create<HighGuid::Player>(guid));
                if (!entry || entry->GuildId != player->GetGuildId())
                    continue;       // has left; the points are still there on coming back
                auto item = last.find(guid);
                rows.push_back(Acore::StringFormat("{},{},{},{},{},{},{:.2f},{},{}", entry->Name, entry->Class, uint32(m.category), m.raidCount,
                    std::max(0, m.ep), int32(config.baseGP) + std::max(0, m.gp), Priority(m), item != last.end() ? item->second->item : 0,
                    item != last.end() ? item->second->time : 0));
            }
            SendRows(player, "SM", rows, Acore::StringFormat("SE:{}", expansion));
        }

        void SendEffortTip(Player* player, uint8 expansion, ObjectGuid::LowType guid)
        {
            auto const& members = GetGuildData(player->GetGuildId()).ledgers[expansion].members;
            auto itr = members.find(guid);
            if (itr == members.end())
                return;
            LocaleConstant const locale = player->GetSession()->GetSessionDbcLocale();
            std::string const name = NameOf(guid);
            std::vector<std::string> rows;
            for (RaidEntry const& r : itr->second.raids)
                rows.push_back(Acore::StringFormat("{},{},{},{},{},{},{},{},{},{}", r.time, MapName(r.map, locale), r.bosses, r.firsts, r.attempts,
                    r.epBoss, r.epFirst, r.epAttempt, r.epTime, r.epOfficer));
            SendRows(player, "ET:" + name, rows, Acore::StringFormat("EE:{}:{}:{}:{}", name, itr->second.epEarlier, itr->second.raidsEarlier, itr->second.ep));
        }

        void SendGearTip(Player* player, uint8 expansion, ObjectGuid::LowType guid)
        {
            Ledger const& ledger = GetGuildData(player->GetGuildId()).ledgers[expansion];
            auto itr = ledger.members.find(guid);
            if (itr == ledger.members.end())
                return;
            std::string const name = NameOf(guid);
            std::vector<std::string> rows;
            int32 rest = itr->second.gp;
            uint32 count = itr->second.itemCount;
            for (LootEntry const& l : ledger.loot)
            {
                if (l.winner != guid)
                    continue;
                if (rows.size() == ITEMS_SHOWN)
                    break;
                rows.push_back(Acore::StringFormat("{},{},{},{}", l.item, l.gp, uint32(l.kind), l.time));
                rest -= l.gp;
                count -= l.item ? 1 : 0;
            }
            SendRows(player, "GT:" + name, rows, Acore::StringFormat("GE:{}:{}:{}:{}:{}", name, rest, count, config.baseGP,
                int32(config.baseGP) + itr->second.gp));
        }

        void SendLog(Player* player, uint8 expansion, uint32 mapId, ObjectGuid::LowType guid, uint32 offset)
        {
            Ledger const& ledger = GetGuildData(player->GetGuildId()).ledgers[expansion];
            LocaleConstant const locale = player->GetSession()->GetSessionDbcLocale();
            std::vector<std::string> rows;
            uint32 total = 0;
            for (LootEntry const& l : ledger.loot)
            {
                if ((mapId && l.map != mapId) || (guid && l.winner != guid))
                    continue;
                if (total++ < offset || rows.size() >= LOG_PAGE)
                    continue;
                rows.push_back(Acore::StringFormat("{},{},{},{},{},{},{},{},{},{:.2f},{}", l.id, l.time, NameOf(l.winner), ClassOf(l.winner), l.item,
                    Clean(l.source), MapName(l.map, locale), uint32(l.kind), l.gp, l.pr, l.bids.size()));
            }
            SendRows(player, "LM", rows, Acore::StringFormat("LE:{}:{}", offset, total));
        }

        void SendBids(Player* player, uint32 id)
        {
            for (Ledger const& ledger : GetGuildData(player->GetGuildId()).ledgers)
                for (LootEntry const& l : ledger.loot)
                {
                    if (l.id != id)
                        continue;
                    std::vector<std::string> rows;
                    for (Bid const& b : l.bids)
                        rows.push_back(Acore::StringFormat("{},{},{},{},{:.2f},{:.2f}", NameOf(b.guid), ClassOf(b.guid), uint32(b.kind), b.guest ? 1 : 0,
                            b.pr, b.effective));
                    SendRows(player, Acore::StringFormat("BM:{}", id), rows, Acore::StringFormat("BE:{}", id));
                    return;
                }
        }

        // Who the loot went to, over everything the log still has, and the last raid.
        void SendSummary(Player* player, uint8 expansion)
        {
            Ledger const& ledger = GetGuildData(player->GetGuildId()).ledgers[expansion];
            uint32 items[MAX_CATEGORY] = {}, people[MAX_CATEGORY] = {};
            RaidEntry const* last = nullptr;
            for (auto const& [guid, m] : ledger.members)
            {
                items[m.category] += m.itemCount;
                if (m.raidCount || m.itemCount)
                    ++people[m.category];
                for (RaidEntry const& r : m.raids)
                    if (r.map && (!last || r.time > last->time || (r.instance == last->instance && r.bosses > last->bosses)))
                        last = &r;
            }
            uint32 won = 0, started = last ? last->time : 0;
            if (last)
            {
                for (auto const& [guid, m] : ledger.members)
                    for (RaidEntry const& r : m.raids)
                        if (r.instance == last->instance && r.map == last->map)
                            started = std::min(started, r.time);
                for (LootEntry const& l : ledger.loot)
                    won += l.item && l.map == last->map && l.time >= started ? 1 : 0;
            }
            SendAddon(player, Acore::StringFormat("SU:{},{};{},{};{},{}:{}:{}:{}:{}", items[0], people[0], items[1], people[1], items[2], people[2],
                last ? MapName(last->map, player->GetSession()->GetSessionDbcLocale()) : "", started, won, last ? last->bosses : 0));
        }

        // The raid's Dungeon Finder entry: the client has its picture under that id.
        uint32 FinderId(RaidInfo const& raid)
        {
            uint32 any = 0;
            for (uint32 i = 0; i < sLFGDungeonStore.GetNumRows(); ++i)
                if (LFGDungeonEntry const* lfg = sLFGDungeonStore.LookupEntry(i))
                    if (lfg->MapID == raid.map && lfg->TypeID == 2)
                    {
                        if (lfg->ExpansionLevel == raid.expansion)
                            return lfg->ID;
                        any = any ? any : lfg->ID;
                    }
            return any;
        }

        void SendRaids(Player* player, uint8 expansion, uint8 size)
        {
            auto const& records = GetGuildData(player->GetGuildId()).bosses;
            LocaleConstant const locale = player->GetSession()->GetSessionDbcLocale();
            bool const progression = HasProgression();
            uint8 const stage = progression ? GetStage(player) : 0;
            std::vector<std::string> rows;
            uint32 allKilled = 0, all = 0;
            for (RaidInfo const& raid : GetRaids(expansion))
            {
                uint32 killed = 0, count = 0;
                for (BossInfo const& boss : GetBosses(raid, raid.difficulty ? raid.difficulty : size, locale))
                {
                    ++count;
                    auto itr = records.find(boss.key);
                    killed += itr != records.end() && itr->second.kills ? 1 : 0;
                }
                allKilled += killed;
                all += count;
                bool const locked = progression && stage < RequiredStage(raid);
                bool const gates = raid.map == 509 || raid.map == 531;
                rows.push_back(Acore::StringFormat("{},{},{},{},{},{},{}", raid.map, raid.difficulty, MapName(raid.map, locale), killed, count,
                    FinderId(raid), !locked ? "" : gates ? "AQ" : MapName(raid.after, locale)));
            }
            SendRows(player, "RM", rows, Acore::StringFormat("RE:{}:{}:{}:{}", expansion, size, allKilled, all));
        }

        void SendBosses(Player* player, uint32 mapId, uint8 difficulty, uint8 size)
        {
            RaidInfo const* raid = FindRaid(mapId, difficulty);
            if (!raid)
                return;
            auto const& records = GetGuildData(player->GetGuildId()).bosses;
            std::vector<std::string> rows;
            for (BossInfo const& boss : GetBosses(*raid, raid->difficulty ? raid->difficulty : size, player->GetSession()->GetSessionDbcLocale()))
            {
                auto itr = records.find(boss.key);
                BossRecord const record = itr != records.end() ? itr->second : BossRecord();
                rows.push_back(Acore::StringFormat("{},{},{},{},{},{},{}", boss.key, Clean(boss.name), boss.creature, record.firstKill, record.lastKill,
                    record.kills, record.attempts));
            }
            SendRows(player, "OM", rows, Acore::StringFormat("OE:{}:{}:{}", mapId, difficulty, size));
        }

        void SendBossLoot(Player* player, uint32 mapId, uint8 difficulty, uint32 key)
        {
            RaidInfo const* raid = FindRaid(mapId, difficulty);
            DungeonEncounterEntry const* encounter = sDungeonEncounterStore.LookupEntry(key);
            if (!raid || !encounter)
                return;
            // Wrath's 10 and 25 player versions each list their own loot, heroic with the normal of its size.
            auto const sameSize = [&](LootEntry const& l)
            {
                return raid->expansion != 2 || l.difficulty == NO_DIFFICULTY || l.difficulty % 2 == encounter->difficulty % 2;
            };
            std::vector<std::string> rows;
            for (LootEntry const& l : GetGuildData(player->GetGuildId()).ledgers[raid->expansion].loot)
                if (l.item && l.map == mapId && l.source == encounter->encounterName[0] && sameSize(l) && rows.size() < 20)
                    rows.push_back(Acore::StringFormat("{},{},{},{}", l.item, NameOf(l.winner), ClassOf(l.winner), l.time));
            SendRows(player, Acore::StringFormat("BL:{}", key), rows, Acore::StringFormat("BX:{}", key));
        }

        void SendPrice(Player* player, uint32 itemId)
        {
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(itemId);
            // Only what can come from a raid: gear that binds when picked up, and tokens.
            if (!IsEPGPItem(proto) || (!GetToken(itemId) && proto->Bonding != BIND_WHEN_PICKED_UP))
            {
                SendAddon(player, Acore::StringFormat("P:{}:0:0:0", itemId));
                return;
            }
            uint8 const expansion = ItemExpansion(proto);
            Use const use = PlayerbotAI::IsTank(player, true) ? USE_TANK : USE_NORMAL;
            uint32 const cost = GetCost(proto, expansion, player->getClass(), use);
            SendAddon(player, Acore::StringFormat("P:{}:{}:{}:{}", itemId, cost,
                std::max<uint32>(1, uint32(std::lround(cost * config.offspecPercent / 100.0f))),
                IsBestInSlot(proto, player->getClass(), BestInSlotList(player), expansion) ? 1 : 0));
        }

        // The answer to the client's own creature query, sent without it having asked: without the record it can't
        // show a creature's model.
        void SendCreature(Player* player, uint32 entry)
        {
            if (!sObjectMgr->GetCreatureTemplate(entry))
                return;
            WorldPacket query(CMSG_CREATURE_QUERY, 4 + 8);
            query << uint32(entry) << ObjectGuid::Empty;
            player->GetSession()->HandleCreatureQueryOpcode(query);
        }

        // --- officers -------------------------------------------------------------------------------

        void OfficerCommand(Player* player, std::vector<std::string_view> const& f)
        {
            if (!IsOfficer(player))
            {
                Tell(player, "Only the guild master and officers can do that.");
                return;
            }
            uint32 const guildId = player->GetGuildId();
            std::string_view const command = f[0];
            std::string result;

            if (command == "APPROVAL")
            {
                SetApproval(guildId, Number<uint8>(f, 1));
                return;
            }
            if (command == "GIVE" || command == "LEAVE")
            {
                ObjectGuid const winner = command == "GIVE" && f.size() > 2 ? sCharacterCache->GetCharacterGuidByName(std::string(f[2])) : ObjectGuid::Empty;
                if (command == "GIVE" && !winner)
                    return;
                result = ApproveRoll(player, Number<uint32>(f, 1), winner.GetCounter());
                if (!result.empty())
                    Tell(player, result);
                return;
            }

            if (command == "COST" || command == "OFFSPEC")
                result = OfficerLootCost(guildId, Number<uint32>(f, 1), std::clamp(Number<int32>(f, 2), 0, MAX_CHANGE), command == "OFFSPEC");
            else if (command == "MOVE")
            {
                ObjectGuid::LowType const to = f.size() > 2 ? MemberNamed(player, f[2]) : 0;
                if (!to)
                {
                    Tell(player, "There's no one in the guild with that name.");
                    return;
                }
                result = OfficerLootMove(guildId, Number<uint32>(f, 1), to, std::clamp(Number<int32>(f, 3), 0, MAX_CHANGE));
            }
            else
            {
                uint8 const expansion = Number<uint8>(f, 1, MAX_EXPANSION);
                ObjectGuid::LowType const guid = f.size() > 2 ? MemberNamed(player, f[2]) : 0;
                int32 const amount = std::clamp(Number<int32>(f, 3), -MAX_CHANGE, MAX_CHANGE);
                if (expansion >= MAX_EXPANSION || !guid)
                {
                    Tell(player, "There's no one in the guild with that name.");
                    return;
                }
                if (command == "EP")
                    result = OfficerEP(guildId, expansion, guid, amount);
                else if (command == "GP")
                    result = OfficerGP(guildId, expansion, guid, amount);
                else if (command == "UNDO")
                    result = OfficerUndo(guildId, expansion, guid);
                else if (command == "RESET")
                    result = OfficerReset(guildId, expansion, guid);
            }
            Tell(player, result.empty() ? "Nothing to change." : result);
            if (!result.empty())
                LOG_INFO("module", "mod-playerbot-epgp: {} (guild {}): {}", player->GetName(), guildId, result);
        }

        void HandleCommand(Player* player, std::string_view message)
        {
            std::vector<std::string_view> const f = Acore::Tokenize(message, ':', true);
            if (f.empty())
                return;
            std::string_view const command = f[0];
            if (command == "HELLO")
            {
                addonPlayers.insert(player->GetGUID());
                SendHello(player);
                SendOpenRolls(player);
                return;
            }
            if (!config.enabled)
                return;
            // Neither of these is about the guild.
            if (command == "PRICE")
                return SendPrice(player, Number<uint32>(f, 1));
            if (command == "MODEL")
                return SendCreature(player, Number<uint32>(f, 1));
            if (!player->GetGuildId())
                return;

            uint8 const expansion = Number<uint8>(f, 1, MAX_EXPANSION);
            bool const valid = expansion < MAX_EXPANSION;
            if (command == "STAND")
            {
                if (valid)
                    SendStandings(player, expansion);
            }
            else if (command == "EPTIP" || command == "GPTIP")
            {
                ObjectGuid::LowType const guid = valid && f.size() > 2 ? MemberNamed(player, f[2]) : 0;
                if (guid)
                    command == "EPTIP" ? SendEffortTip(player, expansion, guid) : SendGearTip(player, expansion, guid);
            }
            else if (command == "LOG")
            {
                if (valid && f.size() > 4)
                    SendLog(player, expansion, Number<uint32>(f, 2), f[3].empty() ? 0 : sCharacterCache->GetCharacterGuidByName(std::string(f[3])).GetCounter(),
                        Number<uint32>(f, 4));
            }
            else if (command == "BIDS")
                SendBids(player, Number<uint32>(f, 1));
            else if (command == "SUM")
            {
                if (valid)
                    SendSummary(player, expansion);
            }
            else if (command == "RAIDS")
            {
                if (valid)
                    SendRaids(player, expansion, std::min<uint8>(Number<uint8>(f, 2), 1));
            }
            else if (command == "BOSSES")
                SendBosses(player, Number<uint32>(f, 1), Number<uint8>(f, 2), std::min<uint8>(Number<uint8>(f, 3), 1));
            else if (command == "BOSSLOOT")
                SendBossLoot(player, Number<uint32>(f, 1), Number<uint8>(f, 2), Number<uint32>(f, 3));
            else if (command == "APPROVAL" || command == "GIVE" || command == "LEAVE" || command == "EP" || command == "GP" || command == "UNDO" ||
                command == "RESET" || command == "COST" || command == "OFFSPEC" || command == "MOVE")
                OfficerCommand(player, f);
        }

        bool TooMany(Player* player)
        {
            Milliseconds const now = GameTime::GetGameTimeMS();
            Window& w = requests[player->GetGUID()];
            if (now - w.start > REQUEST_WINDOW)
                w = { now, 0 };
            return ++w.count > REQUESTS;
        }

        class AddonPlayerScript : public PlayerScript
        {
        public:
            AddonPlayerScript() : PlayerScript("PlayerbotEPGPAddonPlayerScript", {
                PLAYERHOOK_CAN_PLAYER_USE_PRIVATE_CHAT, PLAYERHOOK_ON_LOGOUT, PLAYERHOOK_ON_MAP_CHANGED, PLAYERHOOK_ON_DELETE }) { }

            // CMSG_MESSAGECHAT runs on the world thread, so the ledger and the character cache are safe here.
            bool OnPlayerCanUseChat(Player* player, uint32 type, uint32 language, std::string& msg, Player* receiver) override
            {
                if (type != CHAT_MSG_WHISPER || language != LANG_ADDON || receiver != player)
                    return true;
                std::string const prefixTab = std::string(PREFIX) + "\t";
                if (msg.compare(0, prefixTab.size(), prefixTab) != 0)
                    return true;
                if (!TooMany(player))
                    HandleCommand(player, std::string_view(msg).substr(prefixTab.size()));
                return false;
            }

            void OnPlayerLogout(Player* player) override
            {
                addonPlayers.erase(player->GetGUID());
                requests.erase(player->GetGUID());
            }

            void OnPlayerMapChanged(Player* player) override
            {
                if (Enabled && !IsBot(player))
                    OnRaidEntered(player);
            }

            void OnPlayerDelete(ObjectGuid guid, uint32 /*accountId*/) override
            {
                ForgetMailedItem(guid.GetCounter());
            }
        };

        class EPGPWorldScript : public WorldScript
        {
        public:
            EPGPWorldScript() : WorldScript("PlayerbotEPGPWorldScript", {
                WORLDHOOK_ON_AFTER_CONFIG_LOAD, WORLDHOOK_ON_STARTUP, WORLDHOOK_ON_UPDATE }) { }

            void OnAfterConfigLoad(bool reload) override
            {
                LoadConfig();
                if (!reload)
                    return;
                Enabled = config.enabled;
                for (ObjectGuid guid : addonPlayers)
                    if (Player* player = ObjectAccessor::FindConnectedPlayer(guid))
                        SendHello(player);
            }

            // Always loaded, so turning the module on in the config needs no restart.
            void OnStartup() override
            {
                LoadPrices();
                LoadLedgers();
                LoadLockouts();
                LoadMailedItems();
                Enabled = config.enabled;
            }

            void OnUpdate(uint32 diff) override
            {
                UpdateRolls();      // also lets go of open rolls after the module was turned off
                if (!Enabled)
                    return;
                ProcessRaidEvents(diff);
                UpdateMailedItems(diff);

                notifyTimer += diff;
                if (notifyTimer >= NOTIFY_INTERVAL_MS)
                {
                    notifyTimer = 0;
                    SendNotifications();
                }
                decayTimer += diff;
                if (decayTimer >= DECAY_CHECK_MS)
                {
                    decayTimer = 0;
                    ApplyDecay();
                }
            }

        private:
            uint32 notifyTimer = 0;
            uint32 decayTimer = 0;
        };

        class EPGPGuildScript : public GuildScript
        {
        public:
            EPGPGuildScript() : GuildScript("PlayerbotEPGPGuildScript", { GUILDHOOK_ON_DISBAND }) { }

            void OnDisband(Guild* guild) override { ForgetGuild(guild->GetId()); }
        };
    }

    Config const& GetConfig() { return config; }

    void LoadConfig()
    {
        Config c;
        c.enabled = sConfigMgr->GetOption<bool>("PlayerbotEPGP.Enable", true);
        c.minGuildMembers = sConfigMgr->GetOption<uint32>("PlayerbotEPGP.MinGuildMembers", c.minGuildMembers);
        c.multiplier[CATEGORY_PLAYER] = sConfigMgr->GetOption<float>("PlayerbotEPGP.EP.Players", 1.0f);
        c.multiplier[CATEGORY_ALTBOT] = sConfigMgr->GetOption<float>("PlayerbotEPGP.EP.Altbots", 0.9f);
        c.multiplier[CATEGORY_RANDOM] = sConfigMgr->GetOption<float>("PlayerbotEPGP.EP.RandomBots", 0.75f);
        for (float& m : c.multiplier)
            m = std::clamp(m, 0.0f, 10.0f);
        c.epBoss = sConfigMgr->GetOption<uint32>("PlayerbotEPGP.EP.Boss", c.epBoss);
        c.epFirstKillPercent = sConfigMgr->GetOption<uint32>("PlayerbotEPGP.EP.FirstKillBonus", c.epFirstKillPercent);
        c.epAttempt = sConfigMgr->GetOption<uint32>("PlayerbotEPGP.EP.Attempt", c.epAttempt);
        c.attemptSeconds = sConfigMgr->GetOption<uint32>("PlayerbotEPGP.EP.AttemptSeconds", c.attemptSeconds);
        c.attemptsPerBoss = sConfigMgr->GetOption<uint32>("PlayerbotEPGP.EP.AttemptsPerBoss", c.attemptsPerBoss);
        c.epTime = sConfigMgr->GetOption<uint32>("PlayerbotEPGP.EP.Time", c.epTime);
        c.epTimeMinutes = sConfigMgr->GetOption<uint32>("PlayerbotEPGP.EP.TimeMinutes", c.epTimeMinutes);
        std::string const weights = sConfigMgr->GetOption<std::string>("PlayerbotEPGP.EP.RaidWeights", "");
        for (std::string_view pair : Acore::Tokenize(weights, ',', false))
        {
            std::size_t const colon = pair.find(':');
            if (colon == std::string_view::npos)
                continue;
            std::string_view map = pair.substr(0, colon);
            while (!map.empty() && map.front() == ' ')
                map.remove_prefix(1);
            // "533.40": the 40 player version.
            bool const forty = map.size() > 3 && map.substr(map.size() - 3) == ".40";
            if (forty)
                map.remove_suffix(3);
            Optional<uint32> const id = Acore::StringTo<uint32>(map), weight = Acore::StringTo<uint32>(pair.substr(colon + 1));
            if (id && weight)
                c.raidWeight[*id + (forty ? 10000 : 0)] = *weight;
            else
                LOG_ERROR("module", "mod-playerbot-epgp: PlayerbotEPGP.EP.RaidWeights: can't read '{}'", std::string(pair));
        }
        c.baseGP = std::max<uint32>(1, sConfigMgr->GetOption<uint32>("PlayerbotEPGP.GP.Start", c.baseGP));
        c.offspecPercent = std::min<uint32>(100, sConfigMgr->GetOption<uint32>("PlayerbotEPGP.GP.Offspec", c.offspecPercent));
        c.bisPercent = sConfigMgr->GetOption<uint32>("PlayerbotEPGP.BestInSlotBonus", c.bisPercent);
        c.decayPercent = std::min<uint32>(99, sConfigMgr->GetOption<uint32>("PlayerbotEPGP.WeeklyDecay", c.decayPercent));
        c.rollSeconds = std::clamp<uint32>(sConfigMgr->GetOption<uint32>("PlayerbotEPGP.Loot.RollSeconds", c.rollSeconds), 10, 300);
        // The core's own timer can be made longer, not shorter.
        c.otherRollSeconds = std::clamp<uint32>(sConfigMgr->GetOption<uint32>("PlayerbotEPGP.Loot.OtherRollSeconds", c.otherRollSeconds), 60, 300);
        c.approval = std::min<uint32>(APPROVAL_EPIC, sConfigMgr->GetOption<uint32>("PlayerbotEPGP.Loot.Approval", c.approval));
        c.approvalSeconds = std::clamp<uint32>(sConfigMgr->GetOption<uint32>("PlayerbotEPGP.Loot.ApprovalSeconds", c.approvalSeconds), 15, 600);
        c.logKeep = sConfigMgr->GetOption<uint32>("PlayerbotEPGP.Loot.LogSize", c.logKeep);
        c.announce = sConfigMgr->GetOption<bool>("PlayerbotEPGP.Announce", c.announce);
        config = std::move(c);
    }

    bool IsBot(Player const* player)
    {
        return player->GetSession() && IsBotSession(player->GetSession());
    }

    Category GetCategory(Player* player)
    {
        if (!IsBot(player))
            return CATEGORY_PLAYER;
        return sRandomPlayerbotMgr.IsRandomBot(player) || sRandomPlayerbotMgr.IsAddclassBot(player) ? CATEGORY_RANDOM : CATEGORY_ALTBOT;
    }

    bool IsOfficer(Player* player)
    {
        Guild* guild = player->GetGuild();
        return guild && (guild->GetLeaderGUID() == player->GetGUID() || guild->HasRankRight(player, GR_RIGHT_EOFFNOTE));
    }

    bool HasAddon(ObjectGuid guid) { return addonPlayers.contains(guid); }

    std::string NameOf(ObjectGuid::LowType guid)
    {
        CharacterCacheEntry const* entry = sCharacterCache->GetCharacterCacheByGuid(ObjectGuid::Create<HighGuid::Player>(guid));
        return entry ? entry->Name : "Unknown";
    }

    uint8 ClassOf(ObjectGuid::LowType guid)
    {
        CharacterCacheEntry const* entry = sCharacterCache->GetCharacterCacheByGuid(ObjectGuid::Create<HighGuid::Player>(guid));
        return entry ? entry->Class : 0;
    }

    std::string Clean(std::string text)
    {
        for (char& c : text)
            if (c == ',' || c == ';' || c == ':' || c == '|')
                c = ' ';
        return text;
    }

    void SendAddon(Player* player, std::string const& payload)
    {
        std::string const full = std::string(PREFIX) + "\t" + payload;
        WorldPacket data;
        ChatHandler::BuildChatPacket(data, CHAT_MSG_WHISPER, LANG_ADDON, player, player, full);
        player->GetSession()->SendPacket(&data);
    }

    void SendRows(Player* player, std::string const& header, std::vector<std::string> const& rows, std::string const& end)
    {
        std::string line;
        std::size_t const budget = MAX_PAYLOAD - header.size() - 1;
        for (std::string const& row : rows)
        {
            if (!line.empty() && line.size() + 1 + row.size() > budget)
            {
                SendAddon(player, header + ":" + line);
                line.clear();
            }
            if (!line.empty())
                line += ';';
            line += row;
        }
        if (!line.empty())
            SendAddon(player, header + ":" + line);
        SendAddon(player, end);
    }

    void Tell(Player* player, std::string const& text)
    {
        ChatHandler(player->GetSession()).SendSysMessage("|cffffd100[EPGP]|r " + text);
    }

    void NotifyChanged(uint32 guildId) { changedGuilds.insert(guildId); }

    void SendNotifications()
    {
        if (changedGuilds.empty())
            return;
        for (ObjectGuid guid : addonPlayers)
            if (Player* player = ObjectAccessor::FindConnectedPlayer(guid))
                if (changedGuilds.contains(player->GetGuildId()))
                {
                    SendAddon(player, "CHG");
                    SendHello(player);      // the approval setting is part of it
                }
        changedGuilds.clear();
    }
}

void AddPlayerbotEPGPAddonScripts()
{
    new PlayerbotEPGP::AddonPlayerScript();
    new PlayerbotEPGP::EPGPWorldScript();
    new PlayerbotEPGP::EPGPGuildScript();
}
