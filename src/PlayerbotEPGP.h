/*
 * mod-playerbot-epgp: EPGP loot for guild raids with playerbots.
 *
 * Raiders earn Effort Points (EP) for bosses, pay Gear Points (GP) for the epics they win, and the
 * highest priority (PR = EP / GP) wins a contested item. Players, altbots and random bots all take part.
 *
 * Threads: everything below runs on the world thread. The world script's OnUpdate runs after the map
 * threads have finished their tick, so it may read players, groups and rolls there. The few hooks that
 * fire on a map thread only queue what they saw (PlayerbotEPGPRaids.cpp) or hold a roll open
 * (PlayerbotEPGPLoot.cpp), behind their own locks.
 *
 * Released under the MIT License.
 */

#ifndef MOD_PLAYERBOT_EPGP_H
#define MOD_PLAYERBOT_EPGP_H

#include "DBCEnums.h"
#include "Define.h"
#include "ObjectGuid.h"
#include <atomic>
#include <deque>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class Group;
class Guild;
class Map;
class Player;
struct ItemTemplate;

namespace PlayerbotEPGP
{
    constexpr char const* PREFIX = "PBEPGP";
    constexpr uint8 MAX_EXPANSION = 3;
    constexpr std::size_t RAIDS_KEPT = 5;       // per member; older ones are summed into one line
    constexpr std::size_t ITEMS_SHOWN = 10;     // in a member's GP tooltip
    constexpr std::size_t LOG_PAGE = 50;

    enum Category : uint8
    {
        CATEGORY_PLAYER = 0,
        CATEGORY_ALTBOT = 1,
        CATEGORY_RANDOM = 2,
        MAX_CATEGORY    = 3
    };

    enum Approval : uint8
    {
        APPROVAL_OFF        = 0,
        APPROVAL_LEGENDARY  = 1,    // legendary or better
        APPROVAL_EPIC       = 2     // epic or better: everything EPGP covers
    };

    // What the bidder would use it for, where that changes the price.
    enum Use : uint8
    {
        USE_NORMAL  = 0,
        USE_TANK    = 1,
        USE_OFFHAND = 2
    };

    enum BidKind : uint8
    {
        BID_MAIN        = 0,
        BID_BIS         = 1,        // main spec, best in slot
        BID_OFFSPEC     = 2,
        BID_ADJUSTMENT  = 3         // an officer's GP change, in the loot log without an item
    };

    struct Config
    {
        bool enabled = true;
        uint32 minGuildMembers = 5;
        float multiplier[MAX_CATEGORY] = { 1.0f, 0.9f, 0.75f };
        uint32 epBoss = 100;
        uint32 epFirstKillPercent = 100;
        uint32 epAttempt = 10;
        uint32 attemptSeconds = 30;
        uint32 attemptsPerBoss = 5;
        uint32 epTime = 0;              // EP per epTimeMinutes in a raid with a boss pull in that time
        uint32 epTimeMinutes = 15;
        std::unordered_map<uint32, uint32> raidWeight;  // map id -> percent
        uint32 baseGP = 100;
        uint32 offspecPercent = 25;
        uint32 bisPercent = 50;
        uint32 decayPercent = 0;        // per raid week, 0 = off
        uint32 rollSeconds = 180;
        uint32 otherRollSeconds = 60;   // group loot EPGP has no part in, 60 = as the core has it
        uint32 approval = APPROVAL_LEGENDARY;           // for guilds that haven't chosen
        uint32 approvalSeconds = 120;
        uint32 logKeep = 1000;          // per guild and expansion, 0 = everything
        bool announce = true;
    };

    Config const& GetConfig();
    void LoadConfig();
    // Read by the packet hook on any thread.
    extern std::atomic<bool> Enabled;

    // --- the ledger (PlayerbotEPGPLedger.cpp) ---

    // One raid of one member: what its EP came from.
    struct RaidEntry
    {
        uint32 id = 0;
        uint32 time = 0;
        uint32 map = 0;                 // 0 = an officer's award outside a raid
        uint32 instance = 0;
        uint32 bosses = 0, firsts = 0, attempts = 0;
        int32 epBoss = 0, epFirst = 0, epAttempt = 0, epTime = 0, epOfficer = 0;

        int32 Total() const { return epBoss + epFirst + epAttempt + epTime + epOfficer; }
    };

    struct Member
    {
        Category category = CATEGORY_PLAYER;
        int32 epEarlier = 0, gpEarlier = 0;             // what's no longer kept line by line
        uint32 raidsEarlier = 0, itemsEarlier = 0;
        std::deque<RaidEntry> raids;                    // newest first
        // Summed from the lines above and the loot log, never stored: they can't drift apart.
        int32 ep = 0, gp = 0;
        uint32 raidCount = 0, itemCount = 0;
    };

    struct Bid
    {
        ObjectGuid::LowType guid = 0;
        BidKind kind = BID_MAIN;
        bool guest = false;             // not in the guild: only wins what no member wants
        float pr = 0.0f;
        float effective = 0.0f;         // with the best in slot bonus
    };

    constexpr uint8 NO_DIFFICULTY = 255;    // won before 0.8.3, which didn't save it

    struct LootEntry
    {
        uint32 id = 0;
        uint32 time = 0;
        ObjectGuid::LowType winner = 0;
        uint32 item = 0;                // 0 = an adjustment
        uint32 map = 0;
        uint8 difficulty = NO_DIFFICULTY;
        std::string source;             // the boss
        BidKind kind = BID_MAIN;
        int32 gp = 0;
        float pr = 0.0f;                // when it was won
        std::vector<Bid> bids;
    };

    struct BossRecord
    {
        uint32 firstKill = 0, lastKill = 0;
        uint32 kills = 0, attempts = 0;                 // attempts before the first kill
    };

    struct Ledger
    {
        std::unordered_map<ObjectGuid::LowType, Member> members;
        std::deque<LootEntry> loot;                     // newest first
    };

    struct GuildData
    {
        uint8 approval = APPROVAL_LEGENDARY;
        uint32 decayWeek = 0;
        Ledger ledgers[MAX_EXPANSION];
        std::unordered_map<uint32, BossRecord> bosses;  // by encounter key (Raids.cpp)
    };

    void LoadLedgers();
    GuildData& GetGuildData(uint32 guildId);
    void ForgetGuild(uint32 guildId);
    void ApplyDecay();

    float Priority(Member const& member);
    // PR of a character in the guild, 0 without any EP yet.
    float GetPriority(uint32 guildId, uint8 expansion, ObjectGuid::LowType guid);

    enum EffortType : uint8 { EFFORT_BOSS, EFFORT_FIRST, EFFORT_ATTEMPT, EFFORT_TIME, EFFORT_OFFICER };
    // Adds EP to the member's line for that instance (0 = no raid). Amounts are final: the category's
    // multiplier is already in.
    void AddEffort(uint32 guildId, uint8 expansion, ObjectGuid::LowType guid, Category category, uint32 mapId,
        uint32 instanceId, EffortType type, int32 amount);
    void AddLoot(uint32 guildId, uint8 expansion, LootEntry entry, Category category);
    void SaveBoss(uint32 guildId, uint32 encounter);
    void SetApproval(uint32 guildId, uint8 approval);

    // Officers' changes. Each returns what to tell the officer, empty when nothing changed.
    std::string OfficerEP(uint32 guildId, uint8 expansion, ObjectGuid::LowType guid, int32 amount);
    std::string OfficerGP(uint32 guildId, uint8 expansion, ObjectGuid::LowType guid, int32 amount);
    std::string OfficerReset(uint32 guildId, uint8 expansion, ObjectGuid::LowType guid);
    std::string OfficerUndo(uint32 guildId, uint8 expansion, ObjectGuid::LowType guid);
    std::string OfficerLootCost(uint32 guildId, uint32 lootId, int32 gp, bool offspec);
    std::string OfficerLootMove(uint32 guildId, uint32 lootId, ObjectGuid::LowType to, int32 gp);

    // --- prices and best in slot (PlayerbotEPGPPrices.cpp) ---

    struct Token
    {
        uint8 slot = 0;                 // inventory type it's priced as; 255 = any tier piece
        uint32 itemLevel = 0;
        uint32 reward = 0;              // the item it becomes, when there's only one
    };

    void LoadPrices();
    Token const* GetToken(uint32 itemId);
    // Epic or better gear, and the tokens in mod_playerbot_epgp_token.
    bool IsEPGPItem(ItemTemplate const* proto);
    uint32 GetCost(ItemTemplate const* proto, uint8 expansion, uint8 classId, Use use);
    // Which expansion an item belongs to, by item level.
    uint8 ItemExpansion(ItemTemplate const* proto);
    float SlotFactor(uint32 inventoryType, uint8 classId, Use use);
    uint32 BaseItemLevel(uint8 expansion);
    // Which of the class's best in slot lists is the player's: by talent tree, and a talent where a tree has two builds.
    uint8 BestInSlotList(Player* player);
    bool IsBestInSlot(ItemTemplate const* proto, uint8 classId, uint8 list, uint8 expansion);

    // --- raids (PlayerbotEPGPRaids.cpp) ---

    struct RaidInfo
    {
        uint32 map;
        uint8 expansion;
        uint8 difficulty;               // the first map difficulty of this raid: 2 = progression's 40 players
        uint8 stage;                    // mod-individual-progression stage that opens it
        uint32 weight;                  // percent of a boss's EP
        uint32 after;                   // map of the raid it opens after, 0 = open from the start
    };

    // The raids this server has bosses for, in the order they open.
    std::vector<RaidInfo> GetRaids(uint8 expansion);
    RaidInfo const* FindRaid(uint32 mapId, uint8 difficulty);
    bool HasProgression();
    uint8 GetStage(Player* player);
    uint8 RequiredStage(RaidInfo const& raid);
    uint8 CurrentExpansion(Player* player);

    struct BossInfo
    {
        uint32 key = 0;                 // the encounter's id on the raid's normal difficulty
        uint32 index = 0;
        uint32 creature = 0;
        std::string name;
    };
    std::vector<BossInfo> GetBosses(RaidInfo const& raid, uint8 difficulty, uint8 locale);

    // The guild with the most members in a raid, when it counts as a guild raid. World thread, or the
    // map's own thread.
    uint32 GetRaidGuild(Map const* map);
    // Everyone of the raid in or, as a ghost, around that instance.
    std::vector<Player*> GetRaiders(Map const* map);
    // The boss a looted creature or chest belongs to, for the loot log.
    std::string LootSource(Map* map, ObjectGuid source);

    void LoadLockouts();
    void ProcessRaidEvents(uint32 diff);
    void OnRaidEntered(Player* player);

    // --- rolls (PlayerbotEPGPLoot.cpp) ---

    void UpdateRolls();
    void UpdateMailedItems(uint32 diff);
    void ForgetMailedItem(ObjectGuid::LowType guid);
    void LoadMailedItems();
    // winner 0 = leave it on the corpse. Returns what went wrong, empty when it worked.
    std::string ApproveRoll(Player* officer, uint32 rollId, ObjectGuid::LowType winner);
    void SendOpenRolls(Player* player);

    // --- shared (PlayerbotEPGPAddon.cpp) ---

    bool IsBot(Player const* player);
    Category GetCategory(Player* player);
    bool IsOfficer(Player* player);
    bool HasAddon(ObjectGuid guid);
    std::string NameOf(ObjectGuid::LowType guid);
    uint8 ClassOf(ObjectGuid::LowType guid);
    std::string Clean(std::string text);    // nothing the wire format uses as a separator
    void SendAddon(Player* player, std::string const& payload);
    void SendRows(Player* player, std::string const& header, std::vector<std::string> const& rows, std::string const& end);
    void Tell(Player* player, std::string const& text);
    // Asks the open windows of a guild's players to reload what they show.
    void NotifyChanged(uint32 guildId);
    void SendNotifications();
}

#endif
