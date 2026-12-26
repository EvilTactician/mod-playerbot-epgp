/*
 * mod-playerbot-epgp: raids. Which raids and bosses there are, and the EP for killing them, for serious
 * attempts and, if configured, for time.
 *
 * Boss kills and pulls are seen on the instance's map thread and queued; EP is handed out on the world
 * thread, in ProcessRaidEvents.
 *
 * Released under the MIT License.
 */

#include "PlayerbotEPGP.h"
#include "Chat.h"
#include "Config.h"
#include "Creature.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "Field.h"
#include "GameObject.h"
#include "GameTime.h"
#include "Group.h"
#include "Guild.h"
#include "GuildMgr.h"
#include "InstanceScript.h"
#include "Map.h"
#include "MapMgr.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "QueryResult.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "StringFormat.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <set>
#include <unordered_set>

namespace PlayerbotEPGP
{
    namespace
    {
        constexpr uint32 WARN_DELAY = 60;               // seconds after a player enters the raid
        constexpr uint32 VERDICT_DELAY = 5;             // a kill can be credited a moment after the fight ends
        constexpr uint32 PROGRESSION_QUEST = 66000;     // mod-individual-progression: + the stage
        constexpr uint8 PROGRESSION_STAGES = 18;
        constexpr uint8 STAGE_TBC = 8, STAGE_WOTLK = 13;

        // In the order they open. Every raid on the way counts the same; the optional ones that reset every three
        // days, or are one quick boss, pay half. Difficulty 2 of Naxxramas and Onyxia are progression's 40 player versions.
        std::vector<RaidInfo> const RAIDS =
        {
            // map, expansion, difficulty, stage, weight, opens after
            { 409, 0, 0,  0, 100,   0 },    // Molten Core
            { 249, 0, 2,  1, 100, 409 },    // Onyxia's Lair
            { 469, 0, 0,  2, 100, 249 },    // Blackwing Lair
            { 309, 0, 0,  3,  50, 469 },    // Zul'Gurub
            { 509, 0, 0,  4,  50, 469 },    // Ruins of Ahn'Qiraj
            { 531, 0, 0,  4, 100, 469 },    // Temple of Ahn'Qiraj
            { 533, 0, 2,  6, 100, 531 },    // Naxxramas
            { 532, 1, 0,  8, 100, 533 },    // Karazhan
            { 565, 1, 0,  8, 100, 533 },    // Gruul's Lair
            { 544, 1, 0,  8, 100, 533 },    // Magtheridon's Lair
            { 548, 1, 0,  9, 100, 532 },    // Serpentshrine Cavern
            { 550, 1, 0,  9, 100, 532 },    // Tempest Keep
            { 534, 1, 0, 10, 100, 550 },    // Hyjal Summit
            { 564, 1, 0, 10, 100, 550 },    // Black Temple
            { 568, 1, 0, 12,  50, 564 },    // Zul'Aman
            { 580, 1, 0, 12, 100, 564 },    // Sunwell Plateau
            { 533, 2, 0, 13, 100, 580 },    // Naxxramas
            { 615, 2, 0, 13, 100, 580 },    // The Obsidian Sanctum
            { 616, 2, 0, 13, 100, 580 },    // The Eye of Eternity
            { 624, 2, 0, 13,  50, 580 },    // Vault of Archavon
            { 603, 2, 0, 14, 100, 533 },    // Ulduar
            { 649, 2, 0, 15, 100, 603 },    // Trial of the Crusader
            { 249, 2, 0, 15, 100, 603 },    // Onyxia's Lair
            { 631, 2, 0, 16, 100, 649 },    // Icecrown Citadel
            { 724, 2, 0, 17, 100, 631 },    // The Ruby Sanctum
        };

        // The creatures that start a fight whose kill is credited to something else: one of several bosses, a later
        // phase, or a spell. By the credit's creature or spell.
        std::unordered_map<uint32, std::vector<uint32>> const STARTERS =
        {
            { 12435, { 12557 } },                               // Razorgore: Grethok the Controller
            { 11583, { 10162 } },                               // Nefarian: Lord Victor Nefarius
            { 14509, { 11347, 11348 } },                        // Thekal: his zealots
            { 15083, { 15082, 15084, 15085 } },                 // Edge of Madness
            { 15341, { 15391, 15392, 15389, 15390, 15386, 15388, 15385 } },     // Rajaxx: his officers' waves
            { 15544, { 15511, 15543 } },                        // Silithid Royalty
            { 15275, { 15276 } },                               // Twin Emperors
            { 15727, { 15589 } },                               // C'Thun: the Eye
            { 59450, { 16063, 16064, 16065, 30549, 351037, 351038, 351039, 351040 } },  // The Four Horsemen, and progression's
            { 15928, { 15929, 15930 } },                        // Thaddius: Stalagg and Feugen
            { 351000, { 351001, 351002 } },
            { 16152, { 16151 } },                               // Attumen: Midnight
            { 16812, { 17521, 17533, 17534, 17535, 17543, 17546, 17547, 18168 } },      // Opera
            { 18831, { 18832, 18834, 18835, 18836 } },          // High King Maulgar
            { 17257, { 17256 } },                               // Magtheridon: his channelers
            { 19622, { 20060, 20062, 20063, 20064 } },          // Kael'thas: his advisors
            { 23420, { 23418 } },                               // Reliquary of Souls: Essence of Suffering
            { 23426, { 22949, 22950, 22951, 22952 } },          // The Illidari Council
            { 24892, { 24850 } },                               // Kalecgos
            { 25165, { 25166 } },                               // Eredar Twins
            { 25840, { 25741 } },                               // M'uru
            { 25315, { 25588 } },                               // Kil'jaeden: Hands of the Deceiver
            { 65195, { 32857, 32867, 32927 } },                 // The Iron Council
            { 64899, { 32845 } },                               // Hodir
            { 64985, { 32865 } },                               // Thorim
            { 65074, { 32906 } },                               // Freya
            { 65184, { 32871 } },                               // Algalon
            { 33288, { 33134 } },                               // Yogg-Saron: Sara
            { 34797, { 34796, 34799, 35144 } },                 // Northrend Beasts
            { 68184, { 34441, 34444, 34445, 34447, 34448, 34449, 34450, 34451, 34453, 34454, 34455, 34456, 34458, 34459,
                       34460, 34461, 34463, 34465, 34466, 34467, 34468, 34469, 34470, 34471, 34472, 34473, 34474, 34475 } },   // Faction Champions
            { 34496, { 34497 } },                               // Twin Val'kyr
            { 37970, { 37972, 37973 } },                        // Blood Prince Council
        };

        // Who to show for an encounter whose credit is a spell, an invisible creature or not the boss it's known for.
        std::unordered_map<uint32, uint32> const MODELS =
        {
            { 59450, 16064 },                                   // The Four Horsemen: Thane Korth'azz
            { 22520, 16816 },                                   // Chess: Echo of Medivh
            { 23426, 22949 },                                   // The Illidari Council: Gathios the Shatterer
            { 24892, 24850 },                                   // Kalecgos, not Sathrovarr
            { 25840, 25741 },                                   // M'uru, not Entropius
            { 65195, 32867 },                                   // The Iron Council: Steelbreaker
            { 64899, 32845 },                                   // Hodir
            { 64985, 32865 },                                   // Thorim
            { 65074, 32906 },                                   // Freya
            { 33432, 33350 },                                   // Mimiron, not his tank
            { 65184, 32871 },                                   // Algalon
            { 72959, 36948 },                                   // Icecrown Gunship Battle: Muradin Bronzebeard
            { 72706, 36789 },                                   // Valithria Dreamwalker
            { 68184, 34467 },                                   // Faction Champions: Alyssia Moonstalker
        };

        // Fights in which nothing the raid is credited for enters combat at the start: the instance script says when
        // they start and end. By the script's boss number, and the credit as above.
        struct StateFight { uint32 map, state, credit; };
        std::vector<StateFight> const STATE_FIGHTS =
        {
            { 564, 2, 22841 },                                  // Shade of Akama
            { 631, 2, 72959 },                                  // Icecrown Gunship Battle
            { 631, 10, 72706 },                                 // Valithria Dreamwalker
        };

        struct RaidEvent
        {
            enum { KILL, PULL, STATE_START, STATE_END, STATE, ENTERED, INSTANCE_REMOVED } type;
            uint32 map = 0, instance = 0;
            uint8 difficulty = 0;
            uint32 encounter = 0;
            ObjectGuid boss;                                        // a kill: who died, if anyone did
            uint32 state = 0;                                       // STATE: the instance script's boss number,
            EncounterState value = NOT_STARTED;                     // and what became of it
        };
        std::mutex eventLock;
        std::vector<RaidEvent> events;

        struct Lockout { bool killed = false; uint32 attempts = 0; };
        std::map<uint32, std::map<uint32, Lockout>> lockouts;       // instance -> encounter

        constexpr uint32 NO_STATE = 0xFFFFFFFF;
        constexpr uint32 OBSIDIAN_SANCTUM = 615, SARTHARION = 28860;

        // A fight that's going on.
        struct Pull
        {
            uint32 map = 0;
            uint8 difficulty = 0;
            uint32 encounter = 0;
            ObjectGuid boss;
            uint32 start = 0, end = 0;
            std::size_t raiders = 0, dead = 0;
            bool byState = false;                                   // ends when the instance script says so
            uint32 state = NO_STATE;                                // the instance script's number for it
            std::set<ObjectGuid> fighters;                          // the encounter's creatures that joined in
            bool credited = false;                                  // killed, with others of the encounter still fighting
            bool survived = false;                                  // someone was left standing at the end
            uint32 guild = 0;                                       // whose raid it is, and who's in it: by the time
            std::set<ObjectGuid> members;                           // it's judged they may have released
        };
        // By instance and encounter: a raid can have two bosses on it.
        std::map<std::pair<uint32, uint32>, Pull> pulls;

        // A priest's spirit form isn't standing any more.
        bool Standing(Player const* player) { return player->IsAlive() && !player->HasSpiritOfRedemptionAura(); }

        // The instance's only fight, if it's just the one.
        Pull* OnlyPull(uint32 instance)
        {
            auto const first = pulls.lower_bound({ instance, 0 });
            if (first == pulls.end() || first->first.first != instance)
                return nullptr;
            auto const second = std::next(first);
            return second == pulls.end() || second->first.first != instance ? &first->second : nullptr;
        }

        struct Instance
        {
            uint32 map = 0;
            uint32 lastActivity = 0, timePaid = 0;                  // time EP
            uint32 warnAt = 0;
            uint32 state = NO_STATE, stateTime = 0;                 // the script's last start of a fight
            std::string lastKill;                                   // for chests
        };
        std::unordered_map<uint32, Instance> instances;

        uint32 Now() { return uint32(GameTime::GetGameTime().count()); }

        DungeonEncounterList const* Encounters(uint32 mapId, uint8 difficulty)
        {
            // Icecrown Citadel and the Ruby Sanctum have no list of their own for heroic.
            if (mapId == 631 || mapId == 724)
                difficulty %= 2;
            if (DungeonEncounterList const* list = sObjectMgr->GetDungeonEncounterList(mapId, Difficulty(difficulty)))
                return list;
            return difficulty == 1 || difficulty == 3 ? sObjectMgr->GetDungeonEncounterList(mapId, Difficulty(0)) : nullptr;
        }

        // The encounter a creature belongs to: its credit, or one of the creatures that start it.
        DungeonEncounterEntry const* EncounterOf(Map const* map, uint32 entry, uint32 original)
        {
            DungeonEncounterList const* list = Encounters(map->GetId(), uint8(map->GetDifficulty()));
            if (!list)
                return nullptr;
            for (DungeonEncounter const* e : *list)
            {
                if (e->creditType == ENCOUNTER_CREDIT_KILL_CREATURE && (e->creditEntry == entry || e->creditEntry == original))
                    return e->dbcEntry;
                auto itr = STARTERS.find(e->creditEntry);
                if (itr != STARTERS.end())
                    for (uint32 const starter : itr->second)
                        if (starter == entry || starter == original)
                            return e->dbcEntry;
            }
            return nullptr;
        }

        // One record for normal and heroic: the encounter with the same index on the normal difficulty.
        uint32 RecordKey(RaidInfo const& raid, DungeonEncounterEntry const* encounter)
        {
            if (raid.difficulty || encounter->difficulty < 2)
                return encounter->id;
            if (DungeonEncounterList const* list = Encounters(raid.map, uint8(encounter->difficulty % 2)))
                for (DungeonEncounter const* e : *list)
                    if (e->dbcEntry->encounterIndex == encounter->encounterIndex)
                        return e->dbcEntry->id;
            return encounter->id;
        }

        uint32 WeightOf(RaidInfo const& raid)
        {
            auto const& weights = GetConfig().raidWeight;
            // Progression's 40 player versions share a map with the Wrath ones: "533.40" in the config.
            auto itr = weights.find(raid.difficulty == 2 ? raid.map + 10000 : raid.map);
            return itr != weights.end() ? itr->second : raid.weight;
        }

        void Award(std::vector<Player*> const& raiders, uint32 instance, RaidInfo const& raid, uint32 guildId, EffortType type, float amount)
        {
            for (Player* player : raiders)
            {
                if (player->GetGuildId() != guildId)
                    continue;
                Category const category = GetCategory(player);
                int32 const ep = int32(std::lround(amount * GetConfig().multiplier[category]));
                AddEffort(guildId, raid.expansion, player->GetGUID().GetCounter(), category, raid.map, instance, type, ep);
            }
        }

        void Announce(std::vector<Player*> const& raiders, std::string const& text)
        {
            if (!GetConfig().announce)
                return;
            for (Player* player : raiders)
                if (!IsBot(player))
                    Tell(player, text);
        }

        void SaveLockout(uint32 instance, uint32 encounter, Lockout const& l)
        {
            CharacterDatabase.Execute("REPLACE INTO `mod_playerbot_epgp_lockout` (`instance`, `encounter`, `killed`, `attempts`) "
                "VALUES ({}, {}, {}, {})", instance, encounter, l.killed ? 1 : 0, l.attempts);
        }

        std::string EncounterName(uint32 encounter)
        {
            DungeonEncounterEntry const* entry = sDungeonEncounterStore.LookupEntry(encounter);
            return entry && entry->encounterName[0] ? entry->encounterName[0] : "";
        }

        void Killed(RaidEvent const& event, Map* map)
        {
            RaidInfo const* raid = FindRaid(event.map, event.difficulty);
            DungeonEncounterEntry const* encounter = sDungeonEncounterStore.LookupEntry(event.encounter);
            if (!raid || !encounter)
                return;

            uint32 const key = RecordKey(*raid, encounter);
            pulls.erase({ event.instance, event.encounter });
            Instance& instance = instances[event.instance];
            instance.map = event.map;
            instance.lastActivity = Now();
            instance.lastKill = EncounterName(event.encounter);

            Lockout& lockout = lockouts[event.instance][key];
            if (lockout.killed)
                return;     // some encounters report twice
            lockout.killed = true;
            SaveLockout(event.instance, key, lockout);

            uint32 const guildId = GetRaidGuild(map);
            LOG_INFO("module", "mod-playerbot-epgp: {} was killed, guild {}", instance.lastKill, guildId);
            if (!guildId)
                return;

            BossRecord& record = GetGuildData(guildId).bosses[key];
            bool const first = !record.kills;
            if (first)
                record.firstKill = Now();
            record.lastKill = Now();
            ++record.kills;
            SaveBoss(guildId, key);

            float const amount = GetConfig().epBoss * WeightOf(*raid) / 100.0f;
            std::vector<Player*> const raiders = GetRaiders(map);
            Award(raiders, event.instance, *raid, guildId, EFFORT_BOSS, amount);
            float const bonus = first ? amount * GetConfig().epFirstKillPercent / 100.0f : 0.0f;
            if (bonus > 0.0f)
                Award(raiders, event.instance, *raid, guildId, EFFORT_FIRST, bonus);
            Announce(raiders, Acore::StringFormat("{}{}: {} EP for everyone in the raid{}.", instance.lastKill,
                first ? ", the guild's first kill" : "", std::lround(amount + bonus),
                GetConfig().multiplier[CATEGORY_ALTBOT] != 1.0f || GetConfig().multiplier[CATEGORY_RANDOM] != 1.0f ? " (less for bots)" : ""));
        }

        uint32 CreditOf(Pull const& pull)
        {
            if (DungeonEncounterList const* list = Encounters(pull.map, pull.difficulty))
                for (DungeonEncounter const* e : *list)
                    if (e->dbcEntry->id == pull.encounter)
                        return e->creditType == ENCOUNTER_CREDIT_KILL_CREATURE ? e->creditEntry : 0;
            return 0;
        }

        bool FightersLeft(Pull const& pull, Map* map)
        {
            return std::any_of(pull.fighters.begin(), pull.fighters.end(), [&](ObjectGuid guid)
            {
                Creature* creature = map->GetCreature(guid);
                return creature && creature->IsAlive() && creature->IsInCombat();
            });
        }

        InstanceScript* ScriptOf(Map* map)
        {
            InstanceMap* instance = dynamic_cast<InstanceMap*>(map);
            return instance ? instance->GetInstanceScript() : nullptr;
        }

        // Some encounters give their credit for one creature, in whatever order they die: Lady Sacrolash, Vem.
        bool CreditedTooEarly(Pull const& pull, RaidEvent const& event, Map* map)
        {
            Creature* dead = event.boss ? map->GetCreature(event.boss) : nullptr;
            if (pull.encounter != event.encounter || !dead || dead->IsAlive() || !STARTERS.contains(CreditOf(pull)))
                return false;
            if (InstanceScript* script = pull.state != NO_STATE ? ScriptOf(map) : nullptr)
                return script->GetBossState(pull.state) == IN_PROGRESS;
            return FightersLeft(pull, map);
        }

        // The instance script's own account of a fight. Its DONE counts as the kill, for encounters whose credit can
        // fail to come: three of the four at the Edge of Madness have none, and Akama himself kills his shade.
        void StateChanged(RaidEvent const& event, Map* map)
        {
            if (event.value == IN_PROGRESS)
            {
                Instance& instance = instances[event.instance];
                instance.state = event.state;
                instance.stateTime = Now();
                if (Pull* pull = OnlyPull(event.instance); pull && pull->state == NO_STATE)
                    pull->state = event.state;
                return;
            }
            if (event.value != DONE)
                return;
            // The script refuses DONE while others of the encounter live.
            if (InstanceScript* script = ScriptOf(map); script && script->GetBossState(event.state) != DONE)
                return;
            Pull const* found = nullptr;
            for (auto itr = pulls.lower_bound({ event.instance, 0 }); itr != pulls.end() && itr->first.first == event.instance; ++itr)
                if (itr->second.state == event.state)
                    found = &itr->second;
            if (!found)
                if (Pull const* pull = OnlyPull(event.instance); pull && pull->state == NO_STATE && !FightersLeft(*pull, map))
                    found = pull;
            if (!found)
                return;
            RaidEvent const kill{ RaidEvent::KILL, found->map, event.instance, found->difficulty, found->encounter, {} };
            Killed(kill, map);
        }

        void Judge(uint32 instance, Pull const& pull, Map* map);

        void Pulled(RaidEvent const& event, Map* map)
        {
            Instance& instance = instances[event.instance];
            instance.map = event.map;
            instance.lastActivity = Now();
            auto itr = pulls.find({ event.instance, event.encounter });
            if (itr != pulls.end())
            {
                Pull& pull = itr->second;
                if (!pull.end || Now() <= pull.end + VERDICT_DELAY)
                {
                    // Still the same fight, or its next phase a moment after the last one.
                    if (pull.end)
                        pull.boss = event.boss;
                    pull.end = 0;
                    if (event.boss)
                        pull.fighters.insert(event.boss);
                    return;
                }
                // The last try is over but not judged yet.
                Pull const ended = pull;
                pulls.erase(itr);
                if (map)
                    Judge(event.instance, ended, map);
            }

            Pull pull;
            pull.byState = event.type == RaidEvent::STATE_START;
            pull.map = event.map;
            pull.difficulty = event.difficulty;
            pull.encounter = event.encounter;
            pull.boss = event.boss;
            pull.start = Now();
            if (event.boss)
                pull.fighters.insert(event.boss);
            // Sartharion's drakes are bosses of their own, but in his fight they're part of it.
            if (pull.map == OBSIDIAN_SANCTUM && CreditOf(pull) != SARTHARION)
                for (auto const& [key, other] : pulls)
                    if (key.first == event.instance && !other.end && CreditOf(other) == SARTHARION)
                        return;
            // The script may have called it before the creature entered combat.
            InstanceScript* script = map ? ScriptOf(map) : nullptr;
            if (instance.state != NO_STATE && (script ? script->GetBossState(instance.state) == IN_PROGRESS : Now() <= instance.stateTime + VERDICT_DELAY))
            {
                bool taken = false;
                for (auto const& [key, other] : pulls)
                    taken |= key.first == event.instance && other.state == instance.state;
                if (!taken)
                    pull.state = instance.state;
            }
            LOG_INFO("module", "mod-playerbot-epgp: {} was pulled", EncounterName(pull.encounter));
            pulls[{ event.instance, event.encounter }] = std::move(pull);
        }

        // The fight ended without a kill. A serious wipe on a boss the guild hasn't killed pays a little EP.
        // Returns what came of it, for the log.
        std::string Wiped(uint32 instanceId, Pull const& pull)
        {
            Config const& config = GetConfig();
            RaidInfo const* raid = FindRaid(pull.map, pull.difficulty);
            DungeonEncounterEntry const* encounter = sDungeonEncounterStore.LookupEntry(pull.encounter);
            if (!raid || !encounter)
                return "not a raid boss";
            if (pull.end - pull.start < config.attemptSeconds)
                return Acore::StringFormat("too short to count, it takes {} seconds", config.attemptSeconds);
            if (pull.dead * 2 < pull.raiders)
                return "not enough dead to count, it takes half the raid";
            if (!pull.guild)
                return Acore::StringFormat("not a guild raid, it takes {} members", config.minGuildMembers);
            uint32 const key = RecordKey(*raid, encounter);
            BossRecord& record = GetGuildData(pull.guild).bosses[key];
            if (record.kills)
                return "the guild has killed it before";
            ++record.attempts;
            SaveBoss(pull.guild, key);

            Lockout& lockout = lockouts[instanceId][key];
            if (!config.epAttempt || lockout.attempts >= config.attemptsPerBoss)
                return Acore::StringFormat("attempt {}, without EP", record.attempts);
            ++lockout.attempts;
            SaveLockout(instanceId, key, lockout);
            std::vector<Player*> raiders;
            for (ObjectGuid guid : pull.members)
                if (Player* player = ObjectAccessor::FindPlayer(guid))
                    raiders.push_back(player);
            Award(raiders, instanceId, *raid, pull.guild, EFFORT_ATTEMPT, float(config.epAttempt));
            Announce(raiders, Acore::StringFormat("Attempt {} on {}: {} EP ({} of {} attempts that give EP this lockout).", record.attempts,
                EncounterName(pull.encounter), config.epAttempt, lockout.attempts, config.attemptsPerBoss));
            return Acore::StringFormat("attempt {}", record.attempts);
        }

        // Once it's certain the fight won't go on.
        void Judge(uint32 instance, Pull const& pull, Map* map)
        {
            Creature* boss = map->GetCreature(pull.boss);
            std::string verdict;
            if (pull.survived && pull.credited)
            {
                Killed({ RaidEvent::KILL, pull.map, instance, pull.difficulty, pull.encounter, {} }, map);
                verdict = "a kill";
            }
            // A boss that died without credit, to a GM's .die say, didn't beat the raid.
            else if (pull.survived && boss && !boss->IsAlive() && boss->GetEntry() == CreditOf(pull))
                verdict = "the boss died without credit";
            else
                verdict = Wiped(instance, pull);
            LOG_INFO("module", "mod-playerbot-epgp: {} ended after {} seconds with {} of {} dead, guild {}: {}", EncounterName(pull.encounter),
                pull.end - pull.start, pull.dead, pull.raiders, pull.guild, verdict);
        }

        // Whether the instance script says the fight goes on.
        bool ScriptInProgress(Pull const& pull, uint32 instance, Map* map)
        {
            InstanceScript* script = ScriptOf(map);
            if (!script)
                return false;
            if (pull.state != NO_STATE)
                return script->GetBossState(pull.state) == IN_PROGRESS;
            // Its own answer, not an override's: the Vault of Archavon's also covers Wintergrasp.
            return OnlyPull(instance) && script->InstanceScript::IsEncounterInProgress();
        }

        void UpdatePulls()
        {
            std::vector<std::pair<uint32, Pull>> over;
            for (auto itr = pulls.begin(); itr != pulls.end();)
            {
                Pull& pull = itr->second;
                uint32 const instance = itr->first.first;
                Map* map = sMapMgr->FindMap(pull.map, instance);
                if (!map)
                {
                    itr = pulls.erase(itr);
                    continue;
                }

                if (!pull.end)
                {
                    std::size_t dead = 0, fighting = 0, standing = 0;
                    std::vector<Player*> const raiders = GetRaiders(map);
                    for (Player* player : raiders)
                    {
                        bool const up = Standing(player);
                        dead += up ? 0 : 1;
                        standing += up && player->GetMap() == map ? 1 : 0;
                        fighting += up && player->IsInCombat() && player->GetMap() == map ? 1 : 0;
                        pull.members.insert(player->GetGUID());
                    }
                    if (uint32 const guild = GetRaidGuild(map))
                        pull.guild = guild;
                    pull.raiders = std::max(pull.raiders, raiders.size());
                    pull.dead = std::max(pull.dead, dead);
                    Creature* boss = map->GetCreature(pull.boss);
                    // A boss may leave combat between phases and a raid may sit in vehicles, so the instance script counts
                    // too. A script that forgets to reset doesn't matter: with nobody left standing it's over.
                    bool const going = pull.credited ? fighting > 0 : pull.byState || ScriptInProgress(pull, instance, map) ||
                        (boss && boss->IsAlive() ? boss->IsInCombat() : fighting > 0);
                    if (!standing || !going)
                    {
                        pull.end = Now();
                        pull.survived = standing > 0;
                    }
                }
                else if (Now() >= pull.end + VERDICT_DELAY)
                {
                    over.emplace_back(instance, std::move(pull));
                    itr = pulls.erase(itr);
                    continue;
                }
                ++itr;
            }
            for (auto const& [instance, pull] : over)
                if (Map* map = sMapMgr->FindMap(pull.map, instance))
                    Judge(instance, pull, map);
        }

        void PayTime()
        {
            Config const& config = GetConfig();
            if (!config.epTime || !config.epTimeMinutes)
                return;
            uint32 const interval = config.epTimeMinutes * MINUTE;
            for (auto& [id, instance] : instances)
            {
                if (!instance.lastActivity)
                    continue;
                if (!instance.timePaid)
                    instance.timePaid = instance.lastActivity;
                if (Now() - instance.timePaid < interval)
                    continue;
                bool const active = instance.lastActivity >= instance.timePaid;
                instance.timePaid = Now();
                Map* map = active ? sMapMgr->FindMap(instance.map, id) : nullptr;
                RaidInfo const* raid = map ? FindRaid(instance.map, uint8(map->GetDifficulty())) : nullptr;
                uint32 const guildId = raid ? GetRaidGuild(map) : 0;
                if (guildId)
                    Award(GetRaiders(map), id, *raid, guildId, EFFORT_TIME, float(config.epTime));
            }
        }

        // Once per raid: what would get in the way of loot.
        void Warn(uint32 id, Instance& instance)
        {
            Map* map = sMapMgr->FindMap(instance.map, id);
            uint32 const guildId = map ? GetRaidGuild(map) : 0;
            if (!guildId)
                return;
            std::vector<Player*> const raiders = GetRaiders(map);
            std::string full;
            uint32 count = 0;
            Group* group = nullptr;
            for (Player* player : raiders)
            {
                group = player->GetGroup();
                if (!IsBot(player) || player->GetGuildId() != guildId || player->GetFreeInventorySpace())
                    continue;
                if (++count <= 5)
                    full += (full.empty() ? "" : ", ") + player->GetName();
            }
            for (Player* player : raiders)
            {
                if (IsBot(player))
                    continue;
                if (count)
                    Tell(player, Acore::StringFormat("Full bags: {}{}. An item they win waits in their mail until there's room.", full,
                        count > 5 ? Acore::StringFormat(" and {} more", count - 5) : ""));
                if (group && group->GetLootMethod() != GROUP_LOOT && group->GetLootMethod() != NEED_BEFORE_GREED)
                    Tell(player, "EPGP needs Group Loot. With the current loot method, items are handed out without it.");
            }
        }

        class RaidGlobalScript : public GlobalScript
        {
        public:
            RaidGlobalScript() : GlobalScript("PlayerbotEPGPRaidGlobalScript", {
                GLOBALHOOK_ON_AFTER_UPDATE_ENCOUNTER_STATE, GLOBALHOOK_ON_BEFORE_SET_BOSS_STATE, GLOBALHOOK_ON_INSTANCEID_REMOVED }) { }

            void OnBeforeSetBossState(uint32 id, EncounterState newState, EncounterState oldState, Map* map) override
            {
                // TO_BE_DECIDED: a saved instance being loaded.
                if (!Enabled || !map || !map->IsRaid() || newState == oldState || oldState == TO_BE_DECIDED)
                    return;
                StateFights(id, newState, oldState, map);
                if (newState == IN_PROGRESS || newState == DONE)
                {
                    std::lock_guard<std::mutex> guard(eventLock);
                    events.push_back({ RaidEvent::STATE, map->GetId(), map->GetInstanceId(), uint8(map->GetDifficulty()), 0, {}, id, newState });
                }
            }

            static void StateFights(uint32 id, EncounterState newState, EncounterState oldState, Map* map)
            {
                if ((newState == IN_PROGRESS) == (oldState == IN_PROGRESS))
                    return;
                for (StateFight const& fight : STATE_FIGHTS)
                {
                    if (fight.map != map->GetId() || fight.state != id)
                        continue;
                    DungeonEncounterList const* list = Encounters(map->GetId(), uint8(map->GetDifficulty()));
                    if (!list)
                        return;
                    for (DungeonEncounter const* e : *list)
                        if (e->creditEntry == fight.credit)
                        {
                            std::lock_guard<std::mutex> guard(eventLock);
                            events.push_back({ newState == IN_PROGRESS ? RaidEvent::STATE_START : RaidEvent::STATE_END, map->GetId(),
                                map->GetInstanceId(), uint8(map->GetDifficulty()), e->dbcEntry->id, {} });
                            return;
                        }
                }
            }

            void OnAfterUpdateEncounterState(Map* map, EncounterCreditType type, uint32 creditEntry, Unit* source, Difficulty /*difficulty*/,
                std::list<DungeonEncounter const*> const* encounters, uint32 /*dungeonCompleted*/, bool /*updated*/) override
            {
                if (!Enabled || !map || !map->IsRaid() || !encounters)
                    return;
                for (DungeonEncounter const* e : *encounters)
                    if (e->creditType == type && e->creditEntry == creditEntry)
                    {
                        std::lock_guard<std::mutex> guard(eventLock);
                        events.push_back({ RaidEvent::KILL, map->GetId(), map->GetInstanceId(), uint8(map->GetDifficulty()), e->dbcEntry->id,
                            source ? source->GetGUID() : ObjectGuid::Empty });
                        return;
                    }
            }

            void OnInstanceIdRemoved(uint32 instanceId) override
            {
                std::lock_guard<std::mutex> guard(eventLock);
                events.push_back({ RaidEvent::INSTANCE_REMOVED, 0, instanceId, 0, 0, {} });
            }
        };

        class RaidUnitScript : public UnitScript
        {
        public:
            RaidUnitScript() : UnitScript("PlayerbotEPGPRaidUnitScript", true, { UNITHOOK_ON_UNIT_ENTER_COMBAT }) { }

            void OnUnitEnterCombat(Unit* unit, Unit* /*victim*/) override
            {
                if (!Enabled || !unit->IsCreature())
                    return;
                Map* map = unit->FindMap();
                if (!map || !map->IsRaid())
                    return;
                // Difficulty entries count as the creature they're a version of.
                if (DungeonEncounterEntry const* encounter = EncounterOf(map, unit->GetEntry(), unit->ToCreature()->GetOriginalEntry()))
                {
                    std::lock_guard<std::mutex> guard(eventLock);
                    events.push_back({ RaidEvent::PULL, map->GetId(), map->GetInstanceId(), uint8(map->GetDifficulty()), encounter->id, unit->GetGUID() });
                }
            }
        };
    }

    std::vector<RaidInfo> GetRaids(uint8 expansion)
    {
        std::vector<RaidInfo> list;
        for (RaidInfo const& raid : RAIDS)
            if (raid.expansion == expansion && Encounters(raid.map, raid.difficulty))
                list.push_back(raid);
        return list;
    }

    RaidInfo const* FindRaid(uint32 mapId, uint8 difficulty)
    {
        RaidInfo const* normal = nullptr;
        for (RaidInfo const& raid : RAIDS)
        {
            if (raid.map != mapId)
                continue;
            if (raid.difficulty == difficulty)
                return &raid;
            if (!raid.difficulty)
                normal = &raid;
        }
        return normal;
    }

    bool HasProgression()
    {
        return sObjectMgr->GetQuestTemplate(PROGRESSION_QUEST + 1) && sConfigMgr->GetOption<bool>("IndividualProgression.Enable", false, false);
    }

    uint8 GetStage(Player* player)
    {
        for (uint8 stage = PROGRESSION_STAGES; stage; --stage)
            if (player->GetQuestStatus(PROGRESSION_QUEST + stage) == QUEST_STATUS_REWARDED)
                return stage;
        return 0;
    }

    uint8 RequiredStage(RaidInfo const& raid)
    {
        if (raid.map == 309)
            return sConfigMgr->GetOption<uint8>("IndividualProgression.RequiredZulGurubProgression", raid.stage, false);
        if (raid.map == 568)
            return sConfigMgr->GetOption<uint8>("IndividualProgression.RequiredZulAmanProgression", raid.stage, false);
        return raid.stage;
    }

    uint8 CurrentExpansion(Player* player)
    {
        if (HasProgression())
        {
            uint8 const stage = GetStage(player);
            return stage >= STAGE_WOTLK ? 2 : stage >= STAGE_TBC ? 1 : 0;
        }
        return player->GetLevel() > 70 ? 2 : player->GetLevel() > 60 ? 1 : 0;
    }

    std::vector<BossInfo> GetBosses(RaidInfo const& raid, uint8 difficulty, uint8 locale)
    {
        std::vector<BossInfo> bosses;
        DungeonEncounterList const* list = Encounters(raid.map, difficulty);
        if (!list)
            return bosses;
        for (DungeonEncounter const* e : *list)
        {
            BossInfo info;
            info.key = RecordKey(raid, e->dbcEntry);
            if (std::any_of(bosses.begin(), bosses.end(), [&](BossInfo const& b) { return b.key == info.key; }))
                continue;
            info.index = e->dbcEntry->encounterIndex;
            auto const model = MODELS.find(e->creditEntry);
            info.creature = model != MODELS.end() ? model->second : e->creditType == ENCOUNTER_CREDIT_KILL_CREATURE ? e->creditEntry : 0;
            char const* name = e->dbcEntry->encounterName[locale];
            info.name = name && *name ? name : EncounterName(e->dbcEntry->id);
            bosses.push_back(info);
        }
        std::sort(bosses.begin(), bosses.end(), [](BossInfo const& a, BossInfo const& b) { return a.index < b.index; });
        return bosses;
    }

    uint32 GetRaidGuild(Map const* map)
    {
        std::unordered_map<uint32, uint32> count;
        std::unordered_set<Group*> groups;
        std::unordered_set<Player*> inside;
        for (auto itr = map->GetPlayers().begin(); itr != map->GetPlayers().end(); ++itr)
            if (Player* player = itr->GetSource())
            {
                inside.insert(player);
                if (player->GetGuildId())
                    ++count[player->GetGuildId()];
                if (Group* group = player->GetGroup())
                    groups.insert(group);
            }
        // Whoever died and released is outside, but still in the raid.
        for (Group* group : groups)
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* member = ref->GetSource())
                    if (!member->IsAlive() && !inside.contains(member) && member->GetGuildId())
                        ++count[member->GetGuildId()];
        uint32 best = 0, most = 0;
        for (auto const& [guild, members] : count)
            if (members > most || (members == most && guild < best))
            {
                best = guild;
                most = members;
            }
        return most >= std::max<uint32>(1, GetConfig().minGuildMembers) ? best : 0;
    }

    std::vector<Player*> GetRaiders(Map const* map)
    {
        std::vector<Player*> list;
        std::unordered_set<ObjectGuid> seen;
        std::unordered_set<Group*> groups;
        for (auto itr = map->GetPlayers().begin(); itr != map->GetPlayers().end(); ++itr)
        {
            Player* player = itr->GetSource();
            if (!player || player->IsGameMaster())
                continue;
            if (seen.insert(player->GetGUID()).second)
                list.push_back(player);
            if (Group* group = player->GetGroup())
                groups.insert(group);
        }
        // A released spirit is outside the instance.
        for (Group* group : groups)
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* member = ref->GetSource())
                    if (!member->IsAlive() && !member->IsGameMaster() && seen.insert(member->GetGUID()).second)
                        list.push_back(member);
        return list;
    }

    std::string LootSource(Map* map, ObjectGuid source)
    {
        if (source.IsAnyTypeCreature())
        {
            Creature* creature = map->GetCreature(source);
            uint32 const entry = creature ? creature->GetEntry() : source.GetEntry();
            uint32 const original = creature ? creature->GetOriginalEntry() : entry;
            if (DungeonEncounterEntry const* encounter = EncounterOf(map, entry, original))
                return EncounterName(encounter->id);
            // One of several bosses of an encounter: the one that was just killed.
            auto itr = instances.find(map->GetInstanceId());
            if (creature && (creature->IsDungeonBoss() || creature->isWorldBoss()) && itr != instances.end() && !itr->second.lastKill.empty())
                return itr->second.lastKill;
            if (CreatureTemplate const* proto = sObjectMgr->GetCreatureTemplate(entry))
                return proto->Name;
            return "";
        }
        auto itr = instances.find(map->GetInstanceId());
        return itr != instances.end() ? itr->second.lastKill : "";
    }

    void LoadLockouts()
    {
        lockouts.clear();
        // Instances that reset while the server was off.
        CharacterDatabase.DirectExecute("DELETE FROM `mod_playerbot_epgp_lockout` WHERE `instance` NOT IN (SELECT `id` FROM `instance`)");
        if (QueryResult result = CharacterDatabase.Query("SELECT `instance`, `encounter`, `killed`, `attempts` FROM `mod_playerbot_epgp_lockout`"))
            do
            {
                Field* f = result->Fetch();
                lockouts[f[0].Get<uint32>()][f[1].Get<uint32>()] = { f[2].Get<uint8>() != 0, f[3].Get<uint32>() };
            } while (result->NextRow());
    }

    void OnRaidEntered(Player* player)
    {
        Map* map = player->FindMap();
        if (!map || !map->IsRaid() || !map->GetInstanceId())
            return;
        std::lock_guard<std::mutex> guard(eventLock);
        events.push_back({ RaidEvent::ENTERED, map->GetId(), map->GetInstanceId(), 0, 0, {} });
    }

    void ProcessRaidEvents(uint32 diff)
    {
        std::vector<RaidEvent> list;
        {
            std::lock_guard<std::mutex> guard(eventLock);
            list.swap(events);
        }
        for (RaidEvent const& event : list)
        {
            if (event.type == RaidEvent::INSTANCE_REMOVED)
            {
                pulls.erase(pulls.lower_bound({ event.instance, 0 }), pulls.lower_bound({ event.instance + 1, 0 }));
                instances.erase(event.instance);
                if (lockouts.erase(event.instance))
                    CharacterDatabase.Execute("DELETE FROM `mod_playerbot_epgp_lockout` WHERE `instance` = {}", event.instance);
                continue;
            }
            if (event.type == RaidEvent::ENTERED)
            {
                Instance& instance = instances[event.instance];
                if (!instance.map)
                {
                    instance.map = event.map;
                    instance.warnAt = Now() + WARN_DELAY;
                }
            }
            else if (event.type == RaidEvent::PULL || event.type == RaidEvent::STATE_START)
                Pulled(event, sMapMgr->FindMap(event.map, event.instance));
            else if (event.type == RaidEvent::STATE_END)
            {
                auto itr = pulls.find({ event.instance, event.encounter });
                if (itr != pulls.end() && itr->second.byState && !itr->second.end)
                    itr->second.end = Now();
            }
            else if (Map* map = sMapMgr->FindMap(event.map, event.instance))
            {
                auto itr = pulls.find({ event.instance, event.encounter });
                if (event.type == RaidEvent::STATE)
                    StateChanged(event, map);
                else if (itr != pulls.end() && CreditedTooEarly(itr->second, event, map))
                    itr->second.credited = true;
                else
                    Killed(event, map);
            }
        }

        static uint32 timer = 0;
        timer += diff;
        if (timer < IN_MILLISECONDS)
            return;
        timer = 0;
        UpdatePulls();
        PayTime();
        for (auto& [id, instance] : instances)
            if (instance.warnAt && Now() >= instance.warnAt)
            {
                instance.warnAt = 0;
                Warn(id, instance);
            }
    }
}

void AddPlayerbotEPGPRaidScripts()
{
    new PlayerbotEPGP::RaidGlobalScript();
    new PlayerbotEPGP::RaidUnitScript();
}
