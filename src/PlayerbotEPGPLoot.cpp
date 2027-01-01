/*
 * mod-playerbot-epgp: rolls. In a guild raid the module decides who wins an epic, through the core's own
 * group loot: it holds the roll open, collects what everyone wants, and then finishes it with the winner as
 * the only one who needs it. The core hands out, mails or keeps the item as it does for any roll.
 *
 * - Holding: a roll ends when as many votes are in as there are players rolling. Counting one player extra
 *   keeps it open. If the module is ever out of the picture, the core's own timer still ends the roll.
 * - Players bid with the stock window: Need is main spec, Greed is off-spec.
 * - Bots' own votes don't count. Playerbots is asked what the item is to each bot, so its need and greed
 *   settings make no difference here and stay as they are for everything else.
 *
 * Released under the MIT License.
 */

#include "PlayerbotEPGP.h"
#include "AiFactory.h"
#include "Bag.h"
#include "Creature.h"
#include "DatabaseEnv.h"
#include "Field.h"
#include "GameObject.h"
#include "GameTime.h"
#include "Group.h"
#include "GroupMgr.h"
#include "ItemUsageValue.h"
#include "Mail.h"
#include "Map.h"
#include "MapMgr.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "QueryResult.h"
#include "Opcodes.h"
#include "Player.h"
#include "Playerbots.h"
#include "Random.h"
#include "ScriptMgr.h"
#include "StringFormat.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include <algorithm>
#include <cmath>
#include <mutex>
#include <set>
#include <tuple>
#include <unordered_set>

namespace PlayerbotEPGP
{
    namespace
    {
        constexpr uint32 BOTS_PER_TICK = 10;
        constexpr uint32 LIST_INTERVAL_MS = 500;        // the bid list is sent at most this often per roll
        constexpr std::size_t BIDS_SENT = 10;
        constexpr std::size_t NAMES_SENT = 3;
        constexpr uint32 MAIL_INTERVAL_MS = 10 * IN_MILLISECONDS;

        struct TrackedRoll
        {
            uint32 id = 0;                              // what the addon knows it by
            uint32 group = 0;
            uint32 item = 0;
            int32 random = 0;                           // property, or minus the suffix, as playerbots takes it
            std::unordered_map<ObjectGuid, uint32> shownSlots;  // where each player's game has it, see FindShownRoll
            uint32 map = 0, instance = 0;
            uint32 guild = 0;
            uint8 expansion = 0, difficulty = 0;
            std::string source;
            std::set<ObjectGuid> eligible;              // who was offered the roll
            int64 started = 0;
            bool held = false;
            std::vector<ObjectGuid> botsToAsk;
            bool botsListed = false;
            std::unordered_map<ObjectGuid, BidKind> botBids;
            std::unordered_map<ObjectGuid, uint32> tieBreak;
            // Waiting for an officer.
            bool approval = false;
            int64 approvalEnd = 0;                      // 0 = in line behind the item being decided
            ObjectGuid approver;
            // The bid list as last sent.
            std::size_t shown = 0;
            int64 lastSent = 0;
            bool resend = true;
            bool finishing = false;                     // the core is announcing our result
            bool leftFor = false;                       // an officer keeps it to hand out
            std::string keptFor;                        // nobody wanted it: who may take it
            bool timed = false;                         // the core's own timer is extended
        };
        // Everything on a corpse is rolled for under the corpse's guid, and two instances can have corpses with the same one.
        struct RollKey
        {
            uint32 group = 0;
            ObjectGuid source;                          // corpse or chest
            uint32 slot = 0;                            // the item's place in its loot

            bool operator<(RollKey const& other) const
            {
                return std::tie(group, source, slot) < std::tie(other.group, other.source, other.slot);
            }
        };
        // Written by the packet hooks on map threads (behind the lock) and by UpdateRolls, while those rest.
        std::mutex rollLock;
        std::map<RollKey, TrackedRoll> rolls;
        uint32 lastRollId = 0;
        std::atomic<uint32> rollCount{ 0 };             // so a packet without any roll open costs nothing

        std::unordered_map<ObjectGuid::LowType, std::unordered_set<uint32>> mailed;

        // Rolls that stay the core's own, only with more time, by item: an EPGP raid's blues, greens and what isn't gear,
        // and all group loot EPGP has no part in.
        struct PlainRoll
        {
            uint32 group = 0, map = 0, instance = 0;
            int64 started = 0;
            uint32 seconds = 0;
            bool raid = false;                          // in an EPGP raid
            bool timed = false;
            std::unordered_set<ObjectGuid> noNeed;      // players of a class that can't use it
        };
        std::map<RollKey, PlainRoll> plainRolls;
        constexpr uint32 CORE_ROLL_SECONDS = 60;
        constexpr uint32 CORPSE_SECONDS = 10 * MINUTE;
        constexpr uint32 APPROVAL_HOLD_MS = 60 * IN_MILLISECONDS;

        int64 NowMs() { return int64(GameTime::GetGameTimeMS().count()); }

        Roll* FindRoll(Group* group, RollKey const& key)
        {
            for (Roll const* roll : group->GetRolls())
                if (roll->lootedGUID == key.source && roll->itemSlot == key.slot)
                    return const_cast<Roll*>(roll);
            return nullptr;
        }

        // By the slot in a player's packets: quest items sit in other slots for other players.
        Roll* FindShownRoll(Group* group, ObjectGuid source, uint32 shownSlot, ObjectGuid player)
        {
            for (Roll const* roll : group->GetRolls())
                if (roll->lootedGUID == source && roll->GetSlotFor(player) == shownSlot)
                    return const_cast<Roll*>(roll);
            return nullptr;
        }

        // The same for a roll that's only just starting, which the group doesn't list yet.
        uint32 LootSlot(Map* map, ObjectGuid source, uint32 shownSlot, ObjectGuid player)
        {
            Loot const* loot = nullptr;
            if (Creature* creature = map->GetCreature(source))
                loot = &creature->loot;
            else if (GameObject* go = map->GetGameObject(source))
                loot = &go->loot;
            if (loot)
                for (uint32 slot = 0; slot < loot->items.size() + loot->quest_items.size(); ++slot)
                    if (loot->GetSlotFor(slot, player) == shownSlot)
                        return slot;
            return shownSlot;
        }

        // The core keeps its list of rolls to itself, but ends a roll by its place in it.
        class GroupRolls : public Group
        {
        public:
            static void Count(Group* group, Roll* roll)
            {
                Rolls& list = group->*(&GroupRolls::RollId);
                auto itr = std::find(list.begin(), list.end(), roll);
                if (itr != list.end())
                    group->CountTheRoll(itr);
            }
        };

        bool Hold(TrackedRoll& t, Group* group, RollKey const& key)
        {
            if (t.held)
                return true;
            Roll* roll = FindRoll(group, key);
            if (!roll)
                return false;
            ++roll->totalPlayersRolling;
            t.held = true;
            return true;
        }

        // --- what a bot wants -----------------------------------------------------------------------

        Use UseOf(Player* player, ItemTemplate const* proto)
        {
            uint32 const slot = proto->InventoryType;
            if (slot == INVTYPE_SHIELD || slot == INVTYPE_WEAPON || slot == INVTYPE_WEAPONMAINHAND)
                if (PlayerbotAI::IsTank(player, true))
                    return USE_TANK;
            // A second weapon, next to a main hand that's as good.
            if ((slot == INVTYPE_WEAPON && player->CanDualWield()) || (slot == INVTYPE_2HWEAPON && player->CanTitanGrip()))
                if (Item const* main = player->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND))
                    if (main->GetTemplate()->ItemLevel >= proto->ItemLevel)
                        return USE_OFFHAND;
            return USE_NORMAL;
        }

        uint32 CostFor(Player* player, ItemTemplate const* proto, uint8 expansion, bool offspec)
        {
            uint32 const cost = GetCost(proto, expansion, player->getClass(), UseOf(player, proto));
            return offspec ? std::max<uint32>(1, uint32(std::lround(cost * GetConfig().offspecPercent / 100.0f))) : cost;
        }

        // Playerbots weighs stats, but a big enough item can still win with the wrong ones. Casters and healers
        // want a caster's stats, everyone else a fighter's. Items with neither are playerbots' call.
        bool FitsRole(Player* bot, ItemTemplate const* proto)
        {
            if (proto->InventoryType == INVTYPE_TRINKET || proto->InventoryType == INVTYPE_RELIC)
                return true;
            bool caster = false, fighter = false;
            for (uint32 i = 0; i < proto->StatsCount && i < MAX_ITEM_PROTO_STATS; ++i)
            {
                if (proto->ItemStat[i].ItemStatValue <= 0)
                    continue;
                switch (proto->ItemStat[i].ItemStatType)
                {
                    case ITEM_MOD_INTELLECT:
                    case ITEM_MOD_SPIRIT:
                    case ITEM_MOD_SPELL_POWER:
                    case ITEM_MOD_SPELL_HEALING_DONE:
                    case ITEM_MOD_SPELL_DAMAGE_DONE:
                    case ITEM_MOD_MANA_REGENERATION:
                    case ITEM_MOD_HIT_SPELL_RATING:
                    case ITEM_MOD_CRIT_SPELL_RATING:
                    case ITEM_MOD_HASTE_SPELL_RATING:
                    case ITEM_MOD_SPELL_PENETRATION:
                        caster = true;
                        break;
                    case ITEM_MOD_STRENGTH:
                    case ITEM_MOD_AGILITY:
                    case ITEM_MOD_ATTACK_POWER:
                    case ITEM_MOD_RANGED_ATTACK_POWER:
                    case ITEM_MOD_ARMOR_PENETRATION_RATING:
                    case ITEM_MOD_EXPERTISE_RATING:
                    case ITEM_MOD_DEFENSE_SKILL_RATING:
                    case ITEM_MOD_DODGE_RATING:
                    case ITEM_MOD_PARRY_RATING:
                    case ITEM_MOD_BLOCK_RATING:
                    case ITEM_MOD_BLOCK_VALUE:
                        fighter = true;
                        break;
                    default:
                        break;
                }
            }
            if (caster == fighter)
                return true;
            bool const wantsCaster = !PlayerbotAI::IsTank(bot, true) && (PlayerbotAI::IsHeal(bot, true) || PlayerbotAI::IsCaster(bot, true));
            return wantsCaster == caster;
        }

        template <typename F>
        bool AnyBagItem(Player* player, F const& test)
        {
            for (uint8 i = INVENTORY_SLOT_ITEM_START; i < INVENTORY_SLOT_ITEM_END; ++i)
                if (Item const* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
                    if (test(item))
                        return true;
            for (uint8 b = INVENTORY_SLOT_BAG_START; b < INVENTORY_SLOT_BAG_END; ++b)
                if (Bag* bag = player->GetBagByPos(b))
                    for (uint32 i = 0; i < bag->GetBagSize(); ++i)
                        if (Item const* item = bag->GetItemByPos(uint8(i)))
                            if (test(item))
                                return true;
            return false;
        }

        uint8 EquipSlot(uint32 inventoryType)
        {
            switch (inventoryType)
            {
                case INVTYPE_HEAD:      return EQUIPMENT_SLOT_HEAD;
                case INVTYPE_SHOULDERS: return EQUIPMENT_SLOT_SHOULDERS;
                case INVTYPE_CHEST:     return EQUIPMENT_SLOT_CHEST;
                case INVTYPE_WAIST:     return EQUIPMENT_SLOT_WAIST;
                case INVTYPE_LEGS:      return EQUIPMENT_SLOT_LEGS;
                case INVTYPE_FEET:      return EQUIPMENT_SLOT_FEET;
                case INVTYPE_WRISTS:    return EQUIPMENT_SLOT_WRISTS;
                case INVTYPE_HANDS:     return EQUIPMENT_SLOT_HANDS;
                default:                return EQUIPMENT_SLOT_END;
            }
        }

        bool WantsToken(Player* bot, ItemTemplate const* proto, Token const& token)
        {
            // Quest items everyone can use, like Onyxia's head or a legendary's parts: a bot can't do the quest.
            if ((proto->AllowableClass & CLASSMASK_ALL_PLAYABLE) == CLASSMASK_ALL_PLAYABLE || !(proto->AllowableClass & bot->getClassMask()))
                return false;
            // One it hasn't traded in yet is enough.
            if (AnyBagItem(bot, [&](Item const* item)
                {
                    Token const* other = GetToken(item->GetEntry());
                    return other && other->slot == token.slot && other->itemLevel >= token.itemLevel;
                }))
                return false;
            auto worse = [&](uint8 slot)
            {
                Item const* worn = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
                return !worn || worn->GetTemplate()->ItemLevel < token.itemLevel;
            };
            if (token.slot == 255)
                return worse(EQUIPMENT_SLOT_HEAD) || worse(EQUIPMENT_SLOT_SHOULDERS) || worse(EQUIPMENT_SLOT_CHEST) ||
                    worse(EQUIPMENT_SLOT_LEGS) || worse(EQUIPMENT_SLOT_HANDS);
            uint8 const slot = EquipSlot(token.slot);
            if (slot != EQUIPMENT_SLOT_END)
                return worse(slot);
            // Ahn'Qiraj's weapon tokens.
            return worse(EQUIPMENT_SLOT_MAINHAND);
        }

        // Playerbots asks whether the bot can equip the item right now, which a dead one can't: it counts as alive for
        // the length of the question. Only the state itself changes, and only while the maps rest.
        class AliveForNow : public Unit
        {
        public:
            AliveForNow() = delete;

            struct Guard
            {
                explicit Guard(Unit* unit) : state(unit->*(&AliveForNow::m_deathState)), was(state) { state = DeathState::Alive; }
                ~Guard() { state = was; }
                Guard(Guard const&) = delete;
                Guard& operator=(Guard const&) = delete;

                DeathState& state;
                DeathState const was;
            };
        };

        bool Wants(Player* bot, TrackedRoll const& t, ItemTemplate const* proto, bool bis)
        {
            if (Token const* token = GetToken(t.item))
                return WantsToken(bot, proto, *token);
            PlayerbotAI* ai = GET_PLAYERBOT_AI(bot);
            if (!ai)
                return false;
            // The one it already has, whatever that is worth.
            bool const pairs = proto->InventoryType == INVTYPE_FINGER || proto->InventoryType == INVTYPE_TRINKET ||
                proto->InventoryType == INVTYPE_WEAPON;
            if (bot->GetItemCount(t.item, true) && (!pairs || proto->MaxCount == 1 || proto->HasFlag(ITEM_FLAG_UNIQUE_EQUIPPABLE)))
                return false;
            std::string const param = t.random ? Acore::StringFormat("{},{}", t.item, t.random) : std::to_string(t.item);
            AliveForNow::Guard const alive(bot);
            ItemUsage const usage = ai->GetAiObjectContext()->GetValue<ItemUsage>("item usage", param)->Get();
            if (usage != ITEM_USAGE_EQUIP && usage != ITEM_USAGE_REPLACE)
                return false;
            return bis || FitsRole(bot, proto);
        }

        void AskBots(TrackedRoll& t, Roll const* roll, uint32& budget)
        {
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(t.item);
            if (!t.botsListed)
            {
                t.botsListed = true;
                for (ObjectGuid guid : t.eligible)
                    if (Player* player = ObjectAccessor::FindPlayer(guid))
                        if (IsBot(player))
                            t.botsToAsk.push_back(guid);
            }
            while (budget && !t.botsToAsk.empty())
            {
                --budget;
                ObjectGuid const guid = t.botsToAsk.back();
                t.botsToAsk.pop_back();
                Player* bot = ObjectAccessor::FindPlayer(guid);
                if (!bot || !roll->CanPlayerNeed(guid))
                    continue;
                bool const bis = IsBestInSlot(proto, bot->getClass(), BestInSlotList(bot), t.expansion);
                if (Wants(bot, t, proto, bis))
                    t.botBids[guid] = bis ? BID_BIS : BID_MAIN;
            }
        }

        // --- bids -----------------------------------------------------------------------------------

        Bid MakeBid(TrackedRoll& t, Player* player, BidKind kind)
        {
            Bid bid;
            bid.guid = player->GetGUID().GetCounter();
            bid.kind = kind;
            bid.guest = player->GetGuildId() != t.guild;
            bid.pr = bid.guest ? 0.0f : GetPriority(t.guild, t.expansion, bid.guid);
            bid.effective = kind == BID_BIS ? bid.pr * (1.0f + GetConfig().bisPercent / 100.0f) : bid.pr;
            t.tieBreak.try_emplace(player->GetGUID(), urand(1, 1000000));
            return bid;
        }

        // Members' main spec, then guests' main spec, then off-spec.
        int32 BidRank(Bid const& bid)
        {
            return (bid.kind == BID_OFFSPEC ? 2 : 0) + (bid.guest ? 1 : 0);
        }

        bool Before(TrackedRoll const& t, Bid const& a, Bid const& b)
        {
            if (BidRank(a) != BidRank(b))
                return BidRank(a) < BidRank(b);
            if (std::abs(a.effective - b.effective) > 0.0001f)
                return a.effective > b.effective;
            if ((a.kind == BID_BIS) != (b.kind == BID_BIS))
                return a.kind == BID_BIS;
            auto tie = [&](Bid const& bid)
            {
                auto itr = t.tieBreak.find(ObjectGuid::Create<HighGuid::Player>(bid.guid));
                return itr != t.tieBreak.end() ? itr->second : 0;
            };
            return tie(a) > tie(b);
        }

        // Whether only the random draw puts the first ahead of the second.
        bool FirstPlaceDrawn(std::vector<Bid> const& bids)
        {
            return bids.size() > 1 && BidRank(bids[0]) == BidRank(bids[1]) && std::abs(bids[0].effective - bids[1].effective) <= 0.0001f
                && (bids[0].kind == BID_BIS) == (bids[1].kind == BID_BIS);
        }

        RollVote VoteOf(Roll const* roll, ObjectGuid guid)
        {
            auto itr = roll->playerVote.find(guid);
            return itr != roll->playerVote.end() ? itr->second : NOT_VALID;
        }

        std::vector<Bid> Bids(TrackedRoll& t, Roll const* roll)
        {
            std::vector<Bid> bids;
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(t.item);
            for (ObjectGuid guid : t.eligible)
            {
                Player* player = ObjectAccessor::FindPlayer(guid);
                if (!player || !roll->playerVote.contains(guid))
                    continue;
                if (IsBot(player))
                {
                    auto itr = t.botBids.find(guid);
                    if (itr != t.botBids.end())
                        bids.push_back(MakeBid(t, player, itr->second));
                    continue;
                }
                RollVote const vote = VoteOf(roll, guid);
                if (vote == NEED)
                    bids.push_back(MakeBid(t, player, IsBestInSlot(proto, player->getClass(), BestInSlotList(player), t.expansion) ? BID_BIS : BID_MAIN));
                else if (vote == GREED)
                    bids.push_back(MakeBid(t, player, BID_OFFSPEC));
            }
            std::sort(bids.begin(), bids.end(), [&](Bid const& a, Bid const& b) { return Before(t, a, b); });
            return bids;
        }

        // Players who haven't chosen, and bots that haven't been asked.
        std::vector<std::string> Waiting(TrackedRoll const& t, Roll const* roll)
        {
            std::vector<std::string> names;
            for (ObjectGuid guid : t.eligible)
                if (Player* player = ObjectAccessor::FindPlayer(guid))
                    if (!IsBot(player) && VoteOf(roll, guid) == NOT_EMITED_YET)
                        names.push_back(player->GetName());
            for (ObjectGuid guid : t.botsToAsk)
                if (Player* bot = ObjectAccessor::FindPlayer(guid))
                    names.push_back(bot->GetName());
            return names;
        }

        // Whether the class could ever wear it. Need is for that; Greed stays open.
        bool CanUse(Player const* player, ItemTemplate const* proto)
        {
            if (!(proto->AllowableClass & player->getClassMask()) || !(proto->AllowableRace & player->getRaceMask()))
                return false;
            uint32 const skill = proto->GetSkill();
            return !skill || GetSkillRaceClassInfo(skill, player->getRace(), player->getClass());
        }

        // Things for one class that aren't gear roll as usual, but Need is still for that class: Ancient Petrified Leaf.
        bool ClassAllowed(Player const* player, ItemTemplate const* proto)
        {
            return proto->AllowableClass & player->getClassMask();
        }

        template <typename F>
        void ForAddonPlayers(Group* group, F const& send)
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* player = ref->GetSource())
                    if (HasAddon(player->GetGUID()))
                        send(player);
        }

        // ROLL:<id>:<item>:<random>:<O open / A approval / Q in line for it>:<seconds left>:<cost>:<off-spec cost>:<1 = your class can use it>
        //     :<how many are choosing>:<some of their names>:<who decides>:<1 = you can>:<your priority>:<with bonus>
        // BID:<id>:<name>,<class>,<kind>,<guest>,<pr>,<with bonus>;...   BEND:<id>:<how many in all>:<1 = first place is a random draw>
        void SendList(TrackedRoll& t, Group* group, Roll const* roll)
        {
            std::vector<Bid> const bids = Bids(t, roll);
            std::vector<std::string> const waiting = Waiting(t, roll);
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(t.item);

            std::string names;
            for (std::size_t i = 0; i < waiting.size() && i < NAMES_SENT; ++i)
                names += (i ? "," : "") + waiting[i];
            std::vector<std::string> rows;
            for (std::size_t i = 0; i < bids.size() && i < BIDS_SENT; ++i)
                rows.push_back(Acore::StringFormat("{},{},{},{},{:.2f},{:.2f}", NameOf(bids[i].guid), ClassOf(bids[i].guid),
                    uint32(bids[i].kind), bids[i].guest ? 1 : 0, bids[i].pr, bids[i].effective));
            int64 const end = t.approval ? t.approvalEnd ? t.approvalEnd : NowMs() + int64(GetConfig().approvalSeconds) * IN_MILLISECONDS : t.started + int64(GetConfig().rollSeconds) * IN_MILLISECONDS;
            uint32 const left = uint32(std::max<int64>(0, end - NowMs()) / IN_MILLISECONDS);
            Player* approver = t.approver ? ObjectAccessor::FindPlayer(t.approver) : nullptr;

            ForAddonPlayers(group, [&](Player* player)
            {
                // What this player's Need would count for.
                bool const bis = IsBestInSlot(proto, player->getClass(), BestInSlotList(player), t.expansion);
                Bid const mine = MakeBid(t, player, bis ? BID_BIS : BID_MAIN);
                bool const guest = mine.guest;
                SendAddon(player, Acore::StringFormat("ROLL:{}:{}:{}:{}:{}:{}:{}:{}:{}:{}:{}:{}:{:.2f}:{:.2f}", t.id, t.item, t.random, t.approval ? t.approvalEnd ? "A" : "Q" : "O",
                    left, guest ? 0 : CostFor(player, proto, t.expansion, false), guest ? 0 : CostFor(player, proto, t.expansion, true),
                    CanUse(player, proto) ? 1 : 0, waiting.size(), names, approver ? approver->GetName() : "",
                    t.approval && player->GetGuildId() == t.guild && IsOfficer(player) ? 1 : 0, mine.pr, mine.effective));
                SendRows(player, Acore::StringFormat("BID:{}", t.id), rows, Acore::StringFormat("BEND:{}:{}:{}", t.id, bids.size(), FirstPlaceDrawn(bids) ? 1 : 0));
            });
            t.shown = bids.size() * 1000 + waiting.size();
            t.lastSent = NowMs();
            t.resend = false;
        }

        // --- the end of a roll ----------------------------------------------------------------------

        bool NeedsApproval(GuildData const& data, ItemTemplate const* proto)
        {
            return data.approval == APPROVAL_EPIC || (data.approval == APPROVAL_LEGENDARY && proto->Quality >= ITEM_QUALITY_LEGENDARY);
        }

        // The raid leader if they're an officer, else any officer in the raid. Never a bot.
        Player* PickApprover(Group* group, uint32 guildId)
        {
            auto suits = [&](Player* player) { return player && !IsBot(player) && player->GetGuildId() == guildId && IsOfficer(player); };
            Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID());
            if (suits(leader))
                return leader;
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (suits(ref->GetSource()))
                    return ref->GetSource();
            return nullptr;
        }

        // Keeps the core from ending the roll too early. The roll has a timer, and its corpse one for everything on it.
        // Nor does the corpse disappear while that runs.
        void ExtendTimer(Roll* roll, uint32 mapId, uint32 instance, uint32 ms)
        {
            // The core only lets time pass: a negative step gives some back.
            uint32 const left = roll->GetTimeLeft();
            if (left < ms)
                roll->UpdateTimeout(uint32(int32(left) - int32(ms)));
            Loot* loot = roll->getLoot();
            Map* map = loot ? sMapMgr->FindMap(mapId, instance) : nullptr;
            if (!map)
                return;
            ObjectGuid const source = loot->sourceWorldObjectGUID;
            if (Creature* creature = map->GetCreature(source))
                creature->m_groupLootTimer = std::max(creature->m_groupLootTimer, ms);
            else if (GameObject* go = map->GetGameObject(source))
                go->m_groupLootTimer = std::max(go->m_groupLootTimer, ms);
        }

        // The officer decides on one item at a time, and each gets the full time.
        bool SomethingBeingDecided(TrackedRoll const& t)
        {
            return std::any_of(rolls.begin(), rolls.end(), [&](auto const& other)
            {
                return other.second.id != t.id && other.second.approver == t.approver && other.second.approval && other.second.approvalEnd && !other.second.finishing;
            });
        }

        // The officer's own rolls come first: approvals start once those are answered or over.
        bool StillChoosing(Group* group, ObjectGuid officer)
        {
            std::vector<Roll const*> const open = group->GetRolls();
            return std::any_of(open.begin(), open.end(), [&](Roll const* roll) { return roll->isValid() && VoteOf(roll, officer) == NOT_EMITED_YET; });
        }

        void TellRaid(Group* group, std::string const& text)
        {
            if (!GetConfig().announce)
                return;
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* player = ref->GetSource())
                    if (!IsBot(player))
                        Tell(player, text);
        }

        LootItem* ItemOf(Roll* roll)
        {
            Loot* loot = roll->getLoot();
            if (!loot)
                return nullptr;
            if (roll->itemSlot < loot->items.size())
                return &loot->items[roll->itemSlot];
            std::size_t const quest = roll->itemSlot - loot->items.size();
            return quest < loot->quest_items.size() ? &loot->quest_items[quest] : nullptr;
        }

        std::string ItemLink(ItemTemplate const* proto)
        {
            uint32 const quality = std::min<uint32>(proto->Quality, MAX_ITEM_QUALITY - 1);
            return Acore::StringFormat("|c{:08x}|Hitem:{}:0:0:0:0:0:0:0:0|h[{}]|h|r", ItemQualityColors[quality], proto->ItemId, proto->Name1);
        }

        // A bot that just won a slot isn't after another item for it.
        void DropOtherBids(TrackedRoll const& won, ObjectGuid bot, ItemTemplate const* proto)
        {
            auto slotOf = [](ItemTemplate const* p) -> uint32
            {
                Token const* token = GetToken(p->ItemId);
                uint32 const slot = token ? token->slot : p->InventoryType;
                return slot == INVTYPE_ROBE ? uint32(INVTYPE_CHEST) : slot;
            };
            uint32 const slot = slotOf(proto);
            if (slot == INVTYPE_FINGER || slot == INVTYPE_TRINKET || slot == INVTYPE_WEAPON || slot == 255)
                return;
            for (auto& [guid, other] : rolls)
                if (other.id != won.id && other.group == won.group && slotOf(sObjectMgr->GetItemTemplate(other.item)) == slot)
                    other.resend |= other.botBids.erase(bot) != 0;
        }

        // Still on the corpse: after a long decision a lesser boss's would be gone the next moment.
        void KeepCorpse(Map* map, ObjectGuid source, uint32 seconds = CORPSE_SECONDS)
        {
            if (Creature* creature = map->GetCreature(source))
                if (creature->isDead() && creature->GetCorpseDelay() < seconds)
                    creature->SetCorpseRemoveTime(seconds);
        }

        // An epic everyone passed on is kept for the raid leader, or for an officer when the leader is a bot or not
        // around, so the bots don't pick it up. The core is telling everyone and opens it to all right after.
        void KeepUnwanted(Player* player, ObjectGuid lootedGuid, uint32 shownSlot)
        {
            Group* group = player->GetGroup();
            Map* map = player->FindMap();
            if (!group || !map)
                return;
            Roll* roll = FindShownRoll(group, lootedGuid, shownSlot, player->GetGUID());
            if (!roll)
                return;
            RollKey const key{ uint32(group->GetGUID().GetCounter()), lootedGuid, roll->itemSlot };
            TrackedRoll* t = nullptr;
            {
                std::lock_guard<std::mutex> guard(rollLock);
                auto itr = rolls.find(key);
                if (itr != rolls.end())
                    t = &itr->second;
                else if (auto plain = plainRolls.find(key); plain == plainRolls.end() || !plain->second.raid)
                    return;
            }
            if (t && t->leftFor)
                return;
            LootItem* item = roll->isValid() ? ItemOf(roll) : nullptr;
            ItemTemplate const* proto = item ? sObjectMgr->GetItemTemplate(item->itemid) : nullptr;
            // Everyone in the raid gets the same packet: the first one settles it.
            if (!proto || proto->Quality < ITEM_QUALITY_EPIC || item->is_looted || item->rollWinnerGUID)
                return;
            ObjectGuid const source = roll->getLoot()->sourceWorldObjectGUID;
            Creature* creature = map->GetCreature(source);
            if (!creature && !map->GetGameObject(source))
                return;     // told someone on another map first

            auto suits = [&](Player* other)
            {
                return other && !IsBot(other) && other->FindMap() == map && item->GetAllowedLooters().contains(other->GetGUID()) &&
                    item->AllowedForPlayer(other, source);
            };
            Player* keeper = ObjectAccessor::FindPlayer(group->GetLeaderGUID());
            bool const leader = suits(keeper);
            if (!leader)
            {
                keeper = nullptr;
                uint32 const guildId = GetRaidGuild(map);
                for (GroupReference* ref = group->GetFirstMember(); ref && !keeper; ref = ref->next())
                    if (Player* other = ref->GetSource(); suits(other) && other->GetGuildId() == guildId && IsOfficer(other))
                        keeper = other;
            }
            if (!keeper)
                return;
            item->rollWinnerGUID = keeper->GetGUID();
            KeepCorpse(map, source);
            if (t)
                t->keptFor = keeper->GetName();
            TellRaid(group, Acore::StringFormat("Nobody wanted {}. Only {}{} can loot it now, for no GP.",
                ItemLink(proto), keeper->GetName(), leader ? ", the raid leader," : ""));
        }

        // winner null = nobody. keepFor: who may take an item nobody got, empty = the raid leader.
        void Finish(TrackedRoll& t, Group* group, Roll* roll, Bid const* winner, std::vector<Bid> const& bids, ObjectGuid keepFor)
        {
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(t.item);
            ObjectGuid const winnerGuid = winner ? ObjectGuid::Create<HighGuid::Player>(winner->guid) : ObjectGuid::Empty;
            Player* player = winner ? ObjectAccessor::FindPlayer(winnerGuid) : nullptr;

            // Nobody wants it: whoever chose Disenchant still gets to, as in any roll.
            bool const disenchant = !winner && !keepFor;
            uint8 greed = 0;
            for (auto& [guid, vote] : roll->playerVote)
            {
                if (guid == winnerGuid)
                    vote = NEED;
                else if (disenchant && vote == DISENCHANT)
                    ++greed;
                else
                    vote = PASS;
            }
            roll->totalNeed = winner ? 1 : 0;
            roll->totalGreed = greed;
            roll->totalPass = uint8(roll->playerVote.size() - roll->totalNeed - greed);
            roll->totalPlayersRolling = uint8(roll->playerVote.size());

            LootItem* item = ItemOf(roll);
            ObjectGuid const source = roll->getLoot() ? roll->getLoot()->sourceWorldObjectGUID : ObjectGuid::Empty;
            uint32 const had = player ? player->GetItemCount(t.item, true) : 0;
            t.finishing = true;
            t.leftFor = bool(keepFor);
            GroupRolls::Count(group, roll);      // deletes the roll
            if (item && !item->is_looted)
                if (Map* map = sMapMgr->FindMap(t.map, t.instance))
                    KeepCorpse(map, source);
            if (!winner)
            {
                if (item && keepFor && !item->is_looted)
                    item->rollWinnerGUID = keepFor;
                ForAddonPlayers(group, [&](Player* p) { SendAddon(p, Acore::StringFormat("WON:{}:{}::::::{}", t.id, t.item, t.keptFor)); });
                return;
            }

            Category const category = GetCategory(player);
            uint32 const gp = winner->guest ? 0 : CostFor(player, proto, t.expansion, winner->kind == BID_OFFSPEC);
            if (!winner->guest)
            {
                LootEntry entry;
                entry.winner = winner->guid;
                entry.item = t.item;
                entry.map = t.map;
                entry.difficulty = t.difficulty;
                entry.source = t.source;
                entry.kind = winner->kind;
                entry.gp = int32(gp);
                entry.pr = winner->pr;
                entry.bids = bids;
                AddLoot(t.guild, t.expansion, std::move(entry), category);
            }

            // The next one in line, of the same sort of bid.
            Bid const* next = nullptr;
            for (Bid const& bid : bids)
                if (!next && bid.guid != winner->guid && (bid.kind == BID_OFFSPEC) == (winner->kind == BID_OFFSPEC))
                    next = &bid;
            // An officer may pick someone who wasn't first in line.
            Bid const* passedOver = !bids.empty() && bids.front().guid != winner->guid ? &bids.front() : nullptr;
            std::string text = Acore::StringFormat("{} {} {}", player->GetName(), passedOver ? "was assigned" : "wins", ItemLink(proto));
            if (winner->guest)
                text += " (not in the guild, and no member wanted it)";
            else
                text += Acore::StringFormat(" for {} GP{}. Priority {:.2f}{}", gp, winner->kind == BID_OFFSPEC ? " (off-spec)" : "",
                    winner->effective, winner->kind == BID_BIS ? " (best in slot)" : "");
            if (passedOver)
            {
                std::string const name = NameOf(passedOver->guid);
                if (std::abs(passedOver->effective - winner->effective) < 0.005f)
                    text += Acore::StringFormat(", the same as {}", name);
                else if (passedOver->effective > winner->effective)
                    text += Acore::StringFormat(", which was lower than {} with {:.2f}", name, passedOver->effective);
                else
                    text += Acore::StringFormat(", but {} was first in line with {:.2f}", name, passedOver->effective);
            }
            else if (next)
                text += Acore::StringFormat(", next was {} with {:.2f}", NameOf(next->guid), next->effective);
            TellRaid(group, text + ".");
            ForAddonPlayers(group, [&](Player* p)
            {
                SendAddon(p, Acore::StringFormat("WON:{}:{}:{}:{}:{}:{}:{:.2f}", t.id, t.item, player->GetName(), ClassOf(winner->guid), gp,
                    uint32(winner->kind), winner->effective));
            });

            if (!IsBot(player))
                return;
            DropOtherBids(t, winnerGuid, proto);
            if (player->GetItemCount(t.item, true) > had)
                return;
            if (item && item->is_looted)
            {
                mailed[winner->guid].insert(t.item);
                CharacterDatabase.Execute("REPLACE INTO `mod_playerbot_epgp_mailed` (`guid`, `item`) VALUES ({}, {})", winner->guid, t.item);
                TellRaid(group, Acore::StringFormat("{}'s bags are full: the item waits in the mail until there's room.", player->GetName()));
            }
            else
                TellRaid(group, Acore::StringFormat("{}'s bags are full: the item is still on the corpse, for {} only.", player->GetName(), player->GetName()));
        }

        // Returns whether the roll is over for the module.
        bool Update(TrackedRoll& t, RollKey const& key, uint32& budget)
        {
            Group* group = sGroupMgr->GetGroupByGUID(t.group);
            if (!group || !Hold(t, group, key))
                return true;    // settled by the core, or the raid is gone
            Roll* roll = FindRoll(group, key);
            LootItem* item = roll && roll->isValid() ? ItemOf(roll) : nullptr;
            if (!item || !Enabled)
            {
                // Back to a normal roll: the core counts the votes it has.
                if (roll && t.held)
                    --roll->totalPlayersRolling;
                return true;
            }

            int64 const now = NowMs();
            if (!t.timed)
            {
                t.timed = true;
                for (ObjectGuid guid : t.eligible)
                    if (Player* player = ObjectAccessor::FindPlayer(guid))
                        if (!IsBot(player) && !CanUse(player, sObjectMgr->GetItemTemplate(t.item)))
                            roll->DisallowNeed(guid);
                ExtendTimer(roll, t.map, t.instance, (GetConfig().rollSeconds + 15) * IN_MILLISECONDS);
            }
            AskBots(t, roll, budget);

            if (!t.approval)
            {
                bool const over = now >= t.started + int64(GetConfig().rollSeconds) * IN_MILLISECONDS;
                std::vector<std::string> const waiting = Waiting(t, roll);
                if (!waiting.empty() && !(over && t.botsToAsk.empty()))
                {
                    std::size_t const shown = Bids(t, roll).size() * 1000 + waiting.size();
                    if ((t.resend || shown != t.shown) && now - t.lastSent >= LIST_INTERVAL_MS)
                        SendList(t, group, roll);
                    return false;
                }

                std::vector<Bid> const bids = Bids(t, roll);
                ItemTemplate const* proto = sObjectMgr->GetItemTemplate(t.item);
                Player* approver = !bids.empty() && NeedsApproval(GetGuildData(t.guild), proto) ? PickApprover(group, t.guild) : nullptr;
                if (!approver)
                {
                    Finish(t, group, roll, bids.empty() ? nullptr : &bids.front(), bids, ObjectGuid::Empty);
                    return true;
                }
                t.approval = true;
                t.approver = approver->GetGUID();
                t.resend = true;
            }

            // However many items are in line, their corpse and the core's timer wait.
            ExtendTimer(roll, t.map, t.instance, APPROVAL_HOLD_MS);
            Player* approver = ObjectAccessor::FindPlayer(t.approver);
            if (!t.approvalEnd && approver && !SomethingBeingDecided(t) && !StillChoosing(group, t.approver))
            {
                t.approvalEnd = now + int64(GetConfig().approvalSeconds) * IN_MILLISECONDS;
                t.resend = true;
                std::vector<Bid> const bids = Bids(t, roll);
                if (!HasAddon(t.approver) && !bids.empty())
                    Tell(approver, Acore::StringFormat("{}: {} has the highest priority and gets it in {} seconds. The PlayerbotEPGP addon lets you choose.",
                        ItemLink(sObjectMgr->GetItemTemplate(t.item)), NameOf(bids.front().guid), GetConfig().approvalSeconds));
            }

            if ((t.approvalEnd && now >= t.approvalEnd) || !approver)
            {
                std::vector<Bid> const bids = Bids(t, roll);
                Finish(t, group, roll, bids.empty() ? nullptr : &bids.front(), bids, ObjectGuid::Empty);
                return true;
            }
            if (t.resend && now - t.lastSent >= LIST_INTERVAL_MS)
                SendList(t, group, roll);
            return false;
        }

        // --- packets --------------------------------------------------------------------------------

        // For the game's window, in milliseconds.
        uint32 TimeLeft(int64 started, uint32 seconds)
        {
            return uint32(std::max<int64>(1000, started + int64(seconds) * IN_MILLISECONDS - NowMs()));
        }

        void LimitNeed(WorldPacket& packet, bool noNeed)
        {
            if (noNeed)
                packet.put<uint8>(36, packet.read<uint8>(36) & ~ROLL_FLAG_TYPE_NEED);
        }

        void OnStartRoll(Player* player, WorldPacket& packet)
        {
            // corpse or chest guid, map, slot, item, random suffix, random property, count, countdown, votes
            if (packet.size() < 37)
                return;
            ObjectGuid const lootedGuid(packet.read<uint64>(0));
            uint32 const mapId = packet.read<uint32>(8), shownSlot = packet.read<uint32>(12), itemId = packet.read<uint32>(16);
            Map* map = player->FindMap();
            if (!map || map->GetId() != mapId || !player->GetGroup())
                return;
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(itemId);
            uint32 const guildId = map->IsRaid() ? GetRaidGuild(map) : 0;
            RaidInfo const* raid = guildId ? FindRaid(mapId, uint8(map->GetDifficulty())) : nullptr;

            RollKey const key{ uint32(player->GetGroup()->GetGUID().GetCounter()), lootedGuid, LootSlot(map, lootedGuid, shownSlot, player->GetGUID()) };

            std::lock_guard<std::mutex> guard(rollLock);
            auto itr = rolls.find(key);
            auto plain = plainRolls.find(key);
            // What a roll started as, it stays, also when it's sent again after a relog.
            if (plain != plainRolls.end() || (itr == rolls.end() && (!raid || !IsEPGPItem(proto))))
            {
                if (plain == plainRolls.end())
                {
                    uint32 const seconds = guildId ? GetConfig().rollSeconds : GetConfig().otherRollSeconds;
                    if (!guildId && seconds <= CORE_ROLL_SECONDS)
                        return;
                    plain = plainRolls.emplace(key, PlainRoll{ uint32(player->GetGroup()->GetGUID().GetCounter()), mapId,
                        map->GetInstanceId(), NowMs(), seconds, guildId != 0 }).first;
                }
                PlainRoll& p = plain->second;
                if (p.seconds > CORE_ROLL_SECONDS)
                    packet.put<uint32>(32, TimeLeft(p.started, p.seconds));
                if (!p.raid)
                    return;
                if (!IsBot(player) && proto && !ClassAllowed(player, proto))
                    p.noNeed.insert(player->GetGUID());
                LimitNeed(packet, p.noNeed.contains(player->GetGUID()));
                return;
            }
            if (itr == rolls.end())
            {
                TrackedRoll t;
                t.id = ++lastRollId;
                t.group = player->GetGroup()->GetGUID().GetCounter();
                t.item = itemId;
                uint32 const suffix = packet.read<uint32>(20);
                t.random = suffix ? -int32(suffix) : int32(packet.read<uint32>(24));
                t.map = mapId;
                t.instance = map->GetInstanceId();
                t.guild = guildId;
                t.expansion = raid->expansion;
                t.difficulty = uint8(map->GetDifficulty());
                t.started = NowMs();
                itr = rolls.emplace(key, std::move(t)).first;
                rollCount = uint32(rolls.size());
            }
            TrackedRoll& t = itr->second;
            t.eligible.insert(player->GetGUID());
            t.shownSlots[player->GetGUID()] = shownSlot;

            // The game's window shows this time, and Need only for who can use the item.
            packet.put<uint32>(32, TimeLeft(t.started, GetConfig().rollSeconds));
            LimitNeed(packet, !IsBot(player) && !CanUse(player, proto));
        }

        class LootServerScript : public ServerScript
        {
        public:
            LootServerScript() : ServerScript("PlayerbotEPGPLootServerScript", { SERVERHOOK_ON_PACKET_SENT, SERVERHOOK_CAN_PACKET_SEND }) { }

            // Also called for bots, before a vote is counted: the first vote is where a new roll gets held.
            void OnPacketSent(WorldSession* session, WorldPacket const& packet) override
            {
                if (packet.GetOpcode() == SMSG_LOOT_START_ROLL)
                {
                    if (Enabled && session->GetPlayer())
                        OnStartRoll(session->GetPlayer(), const_cast<WorldPacket&>(packet));
                }
                else if (packet.GetOpcode() == SMSG_LOOT_ALL_PASSED)
                {
                    if (Enabled && session->GetPlayer() && packet.size() >= 12)
                        KeepUnwanted(session->GetPlayer(), ObjectGuid(packet.read<uint64>(0)), packet.read<uint32>(8));
                }
                else if (packet.GetOpcode() == SMSG_LOOT_ROLL && rollCount)
                {
                    Group* group = session->GetPlayer() ? session->GetPlayer()->GetGroup() : nullptr;
                    if (!group)
                        return;
                    std::lock_guard<std::mutex> guard(rollLock);
                    for (auto& [key, t] : rolls)
                        if (!t.held && t.group == group->GetGUID().GetCounter())
                            Hold(t, group, key);
                }
            }

            // Bots' own votes and the dice the core throws for the winner mean nothing here: not shown.
            bool CanPacketSend(WorldSession* session, WorldPacket const& packet) override
            {
                if (packet.GetOpcode() != SMSG_LOOT_ROLL || !rollCount || packet.size() < 24)
                    return true;
                Group* group = session->GetPlayer() ? session->GetPlayer()->GetGroup() : nullptr;
                if (!group)
                    return true;
                ObjectGuid const source(packet.read<uint64>(0));
                uint32 const slot = packet.read<uint32>(8), item = packet.read<uint32>(20);
                ObjectGuid const target(packet.read<uint64>(12));
                bool finishing = false, tracked = false;
                {
                    std::lock_guard<std::mutex> guard(rollLock);
                    for (auto const& [key, t] : rolls)
                    {
                        if (key.source != source || t.item != item || t.group != group->GetGUID().GetCounter())
                            continue;
                        auto shown = t.shownSlots.find(session->GetPlayer()->GetGUID());
                        if ((shown != t.shownSlots.end() ? shown->second : key.slot) == slot)
                        {
                            tracked = true;
                            finishing |= t.finishing;
                        }
                    }
                }
                if (!tracked)
                    return true;
                if (finishing)
                    return packet.read<uint8>(packet.size() - 2) != ROLL_NEED;
                Player* voter = ObjectAccessor::FindConnectedPlayer(target);
                return !voter || !IsBot(voter);
            }
        };
    }

    // The module only gives these more time; the core still runs and ends them.
    void UpdatePlainRolls()
    {
        for (auto itr = plainRolls.begin(); itr != plainRolls.end();)
        {
            Group* group = sGroupMgr->GetGroupByGUID(itr->second.group);
            Roll* roll = group ? FindRoll(group, itr->first) : nullptr;
            if (!roll)
            {
                itr = plainRolls.erase(itr);
                continue;
            }
            if (!itr->second.timed)
            {
                itr->second.timed = true;
                for (ObjectGuid guid : itr->second.noNeed)
                    roll->DisallowNeed(guid);
                if (itr->second.seconds > CORE_ROLL_SECONDS)
                    ExtendTimer(roll, itr->second.map, itr->second.instance, itr->second.seconds * IN_MILLISECONDS);
                // An ordinary corpse lasts a minute: what nobody wanted would be gone the moment the roll is over.
                if (!itr->second.raid)
                    if (Map* map = sMapMgr->FindMap(itr->second.map, itr->second.instance))
                        KeepCorpse(map, roll->getLoot()->sourceWorldObjectGUID, itr->second.seconds + MINUTE);
            }
            ++itr;
        }
    }

    void UpdateRolls()
    {
        UpdatePlainRolls();
        if (!rollCount)
            return;
        uint32 budget = BOTS_PER_TICK;
        std::vector<RollKey> done;
        for (auto& [key, t] : rolls)
        {
            if (t.source.empty())
                if (Group* group = sGroupMgr->GetGroupByGUID(t.group))
                    if (Roll* roll = FindRoll(group, key))
                        if (Loot* loot = roll->getLoot())
                            for (ObjectGuid member : t.eligible)
                                if (Player* player = ObjectAccessor::FindPlayer(member))
                                    if (player->GetMapId() == t.map && player->GetInstanceId() == t.instance)
                                    {
                                        t.source = LootSource(player->GetMap(), loot->sourceWorldObjectGUID);
                                        break;
                                    }
            if (Update(t, key, budget))
            {
                if (!t.finishing)
                    if (Group* group = sGroupMgr->GetGroupByGUID(t.group))
                        ForAddonPlayers(group, [&](Player* player) { SendAddon(player, Acore::StringFormat("GONE:{}", t.id)); });
                done.push_back(key);
            }
        }
        for (RollKey const& key : done)
            rolls.erase(key);
        rollCount = uint32(rolls.size());
    }

    void SendOpenRolls(Player* player)
    {
        Group* group = player->GetGroup();
        if (!group)
            return;
        for (auto& [guid, t] : rolls)
            if (t.group == group->GetGUID().GetCounter())
                t.resend = true;
    }

    std::string ApproveRoll(Player* officer, uint32 rollId, ObjectGuid::LowType winner)
    {
        for (auto itr = rolls.begin(); itr != rolls.end(); ++itr)
        {
            TrackedRoll& t = itr->second;
            if (t.id != rollId)
                continue;
            Group* group = officer->GetGroup();
            if (!t.approval || !group || group->GetGUID().GetCounter() != t.group || officer->GetGuildId() != t.guild || !IsOfficer(officer))
                return "You can't decide on this item.";
            Roll* roll = FindRoll(group, itr->first);
            if (!roll || !roll->isValid() || !ItemOf(roll))
                return "That roll is already over.";
            std::vector<Bid> const bids = Bids(t, roll);
            Bid const* chosen = nullptr;
            for (Bid const& bid : bids)
                if (bid.guid == winner)
                    chosen = &bid;
            if (winner && !chosen)
                return "That player no longer wants it.";
            if (!winner)
                TellRaid(group, Acore::StringFormat("{} is left on the corpse, for {} to hand out.",
                    ItemLink(sObjectMgr->GetItemTemplate(t.item)), officer->GetName()));
            Finish(t, group, roll, chosen, bids, winner ? ObjectGuid::Empty : officer->GetGUID());
            rolls.erase(itr);
            rollCount = uint32(rolls.size());
            return "";
        }
        return "That roll is already over.";
    }

    // --- won items in the mail ----------------------------------------------------------------------

    void LoadMailedItems()
    {
        mailed.clear();
        if (QueryResult result = CharacterDatabase.Query("SELECT `guid`, `item` FROM `mod_playerbot_epgp_mailed`"))
            do
            {
                Field* f = result->Fetch();
                mailed[f[0].Get<uint32>()].insert(f[1].Get<uint32>());
            } while (result->NextRow());
    }

    void ForgetMailedItem(ObjectGuid::LowType guid)
    {
        if (mailed.erase(guid))
            CharacterDatabase.Execute("DELETE FROM `mod_playerbot_epgp_mailed` WHERE `guid` = {}", guid);
    }

    // Bots never open their mail: takes a won item out of it once there's room, as the mailbox would.
    void UpdateMailedItems(uint32 diff)
    {
        static uint32 timer = 0;
        timer += diff;
        if (timer < MAIL_INTERVAL_MS || mailed.empty())
            return;
        timer = 0;

        for (auto itr = mailed.begin(); itr != mailed.end();)
        {
            ObjectGuid::LowType const guid = itr->first;
            Player* bot = ObjectAccessor::FindPlayerByLowGUID(guid);
            if (!bot || !IsBot(bot))
            {
                ++itr;
                continue;
            }
            std::unordered_set<uint32>& items = itr->second;
            std::unordered_set<uint32> const wanted = items;
            for (uint32 const entry : wanted)
            {
                bool waiting = false;
                for (Mail* mail : bot->GetMails())
                {
                    if (mail->state == MAIL_STATE_DELETED || mail->COD || mail->deliver_time > GameTime::GetGameTime().count())
                        continue;
                    auto info = std::find_if(mail->items.begin(), mail->items.end(), [&](MailItemInfo const& m) { return m.item_template == entry; });
                    if (info == mail->items.end())
                        continue;
                    ObjectGuid::LowType const itemGuid = info->item_guid;
                    Item* item = bot->GetMItem(itemGuid);
                    ItemPosCountVec dest;
                    if (!item || bot->CanStoreItem(NULL_BAG, NULL_SLOT, dest, item, false) != EQUIP_ERR_OK)
                    {
                        waiting = true;
                        break;
                    }
                    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
                    mail->RemoveItem(itemGuid);
                    mail->removedItems.push_back(itemGuid);
                    mail->state = MAIL_STATE_CHANGED;
                    bot->m_mailsUpdated = true;
                    bot->RemoveMItem(itemGuid);
                    item->SetState(ITEM_UNCHANGED);
                    bot->MoveItemToInventory(dest, item, true);
                    bot->SaveInventoryAndGoldToDB(trans);
                    // The mail itself is saved with the character; the item must not be in both places until then.
                    trans->Append("DELETE FROM `mail_items` WHERE `item_guid` = {}", itemGuid);
                    CharacterDatabase.CommitTransaction(trans);
                    break;
                }
                if (!waiting)
                {
                    items.erase(entry);
                    CharacterDatabase.Execute("DELETE FROM `mod_playerbot_epgp_mailed` WHERE `guid` = {} AND `item` = {}", guid, entry);
                }
            }
            itr = items.empty() ? mailed.erase(itr) : std::next(itr);
        }
    }
}

void AddPlayerbotEPGPLootScripts()
{
    new PlayerbotEPGP::LootServerScript();
}
