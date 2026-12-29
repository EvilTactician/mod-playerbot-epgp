/*
 * mod-playerbot-epgp: the ledger. Every member's EP and GP, the loot log and the boss records of each
 * guild, one ledger per expansion, in memory and written to the characters database as they change.
 *
 * A member's totals are never stored: EP is the sum of its raid lines, GP the sum of its lines in the
 * loot log, each plus one "earlier" figure for lines that were dropped to keep the tables small.
 *
 * Released under the MIT License.
 */

#include "PlayerbotEPGP.h"
#include "DatabaseEnv.h"
#include "Field.h"
#include "GameTime.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "QueryResult.h"
#include "StringFormat.h"
#include "Timer.h"
#include "Tokenize.h"
#include "StringConvert.h"
#include <algorithm>
#include <cmath>

namespace PlayerbotEPGP
{
    namespace
    {
        constexpr uint32 OFFICER_ATTACH = 6 * HOUR;     // an award joins the member's raid line this recent
        constexpr std::size_t UNDO_KEPT = 20;

        std::unordered_map<uint32, GuildData> guilds;
        uint32 nextRaidId = 1;
        uint32 nextLootId = 1;

        // What an officer's change replaced, newest last. Until the next restart.
        struct Undo
        {
            uint8 expansion;
            ObjectGuid::LowType guid;
            enum { EFFORT, LOOT_REMOVE, LOOT_RESTORE } type;
            int32 amount = 0;
            LootEntry loot;
        };
        std::unordered_map<uint32, std::deque<Undo>> undos;

        uint32 Now() { return uint32(GameTime::GetGameTime().count()); }

        void Remember(uint32 guildId, Undo undo)
        {
            std::deque<Undo>& list = undos[guildId];
            list.push_back(std::move(undo));
            if (list.size() > UNDO_KEPT)
                list.pop_front();
        }

        void SumEffort(Member& m)
        {
            m.ep = m.epEarlier;
            m.raidCount = m.raidsEarlier;
            for (RaidEntry const& raid : m.raids)
            {
                m.ep += raid.Total();
                m.raidCount += raid.map ? 1 : 0;
            }
        }

        void SumGear(Ledger& ledger, ObjectGuid::LowType guid)
        {
            auto itr = ledger.members.find(guid);
            if (itr == ledger.members.end())
                return;
            Member& m = itr->second;
            m.gp = m.gpEarlier;
            m.itemCount = m.itemsEarlier;
            for (LootEntry const& loot : ledger.loot)
            {
                if (loot.winner != guid)
                    continue;
                m.gp += loot.gp;
                m.itemCount += loot.item ? 1 : 0;
            }
        }

        // Bids as "guid,kind,guest,pr,effective;...".
        std::string BidsToText(std::vector<Bid> const& bids)
        {
            std::string text;
            for (Bid const& b : bids)
                text += Acore::StringFormat("{}{},{},{},{:.2f},{:.2f}", text.empty() ? "" : ";", b.guid, uint32(b.kind),
                    b.guest ? 1 : 0, b.pr, b.effective);
            return text;
        }

        std::vector<Bid> BidsFromText(std::string_view text)
        {
            std::vector<Bid> bids;
            for (std::string_view row : Acore::Tokenize(text, ';', false))
            {
                std::vector<std::string_view> f = Acore::Tokenize(row, ',', true);
                if (f.size() != 5)
                    continue;
                Bid b;
                b.guid = Acore::StringTo<uint32>(f[0]).value_or(0);
                b.kind = BidKind(Acore::StringTo<uint8>(f[1]).value_or(0));
                b.guest = f[2] == "1";
                b.pr = Acore::StringTo<float>(f[3]).value_or(0.0f);
                b.effective = Acore::StringTo<float>(f[4]).value_or(0.0f);
                bids.push_back(b);
            }
            return bids;
        }

        void SaveMember(CharacterDatabaseTransaction trans, uint32 guildId, uint8 expansion, ObjectGuid::LowType guid, Member const& m)
        {
            trans->Append("REPLACE INTO `mod_playerbot_epgp_member` (`guildid`, `expansion`, `guid`, `category`, `ep_earlier`, "
                "`raids_earlier`, `gp_earlier`, `items_earlier`) VALUES ({}, {}, {}, {}, {}, {}, {}, {})",
                guildId, expansion, guid, uint32(m.category), m.epEarlier, m.raidsEarlier, m.gpEarlier, m.itemsEarlier);
        }

        void SaveRaid(CharacterDatabaseTransaction trans, uint32 guildId, uint8 expansion, ObjectGuid::LowType guid, RaidEntry const& r)
        {
            trans->Append("REPLACE INTO `mod_playerbot_epgp_raid` (`id`, `guildid`, `expansion`, `guid`, `time`, `map`, `instance`, "
                "`bosses`, `firsts`, `attempts`, `ep_boss`, `ep_first`, `ep_attempt`, `ep_time`, `ep_officer`) "
                "VALUES ({}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {})",
                r.id, guildId, expansion, guid, r.time, r.map, r.instance, r.bosses, r.firsts, r.attempts, r.epBoss, r.epFirst,
                r.epAttempt, r.epTime, r.epOfficer);
        }

        void SaveLoot(CharacterDatabaseTransaction trans, uint32 guildId, uint8 expansion, LootEntry const& l)
        {
            std::string source = l.source, bids = BidsToText(l.bids);
            CharacterDatabase.EscapeString(source);
            CharacterDatabase.EscapeString(bids);
            trans->Append("REPLACE INTO `mod_playerbot_epgp_loot` (`id`, `guildid`, `expansion`, `time`, `winner`, `item`, `map`, "
                "`difficulty`, `source`, `kind`, `gp`, `pr`, `bids`) VALUES ({}, {}, {}, {}, {}, {}, {}, {}, '{}', {}, {}, {:.2f}, '{}')",
                l.id, guildId, expansion, l.time, l.winner, l.item, l.map, l.difficulty, source, uint32(l.kind), l.gp, l.pr, bids);
        }

        void SaveGuild(uint32 guildId, GuildData const& data)
        {
            CharacterDatabase.Execute("REPLACE INTO `mod_playerbot_epgp_guild` (`guildid`, `approval`, `decay_week`) VALUES ({}, {}, {})",
                guildId, data.approval, data.decayWeek);
        }

        // Drops the oldest lines past the limits; what they added up to stays in the "earlier" figures.
        void TrimRaids(CharacterDatabaseTransaction trans, Member& m)
        {
            while (m.raids.size() > RAIDS_KEPT)
            {
                RaidEntry const& old = m.raids.back();
                m.epEarlier += old.Total();
                m.raidsEarlier += old.map ? 1 : 0;
                trans->Append("DELETE FROM `mod_playerbot_epgp_raid` WHERE `id` = {}", old.id);
                m.raids.pop_back();
            }
        }

        void TrimLoot(CharacterDatabaseTransaction trans, uint32 guildId, uint8 expansion, Ledger& ledger)
        {
            uint32 const keep = GetConfig().logKeep;
            while (keep && ledger.loot.size() > keep)
            {
                LootEntry const& old = ledger.loot.back();
                auto itr = ledger.members.find(old.winner);
                if (itr != ledger.members.end())
                {
                    itr->second.gpEarlier += old.gp;
                    itr->second.itemsEarlier += old.item ? 1 : 0;
                    SaveMember(trans, guildId, expansion, old.winner, itr->second);
                }
                trans->Append("DELETE FROM `mod_playerbot_epgp_loot` WHERE `id` = {}", old.id);
                ledger.loot.pop_back();
            }
        }

        void InsertLoot(Ledger& ledger, LootEntry entry)
        {
            auto pos = std::find_if(ledger.loot.begin(), ledger.loot.end(), [&](LootEntry const& l) { return l.id < entry.id; });
            ledger.loot.insert(pos, std::move(entry));
        }

        // An entry by id, with the expansion it's in.
        LootEntry* FindLoot(GuildData& data, uint32 id, uint8& expansion)
        {
            for (uint8 e = 0; e < MAX_EXPANSION; ++e)
                for (LootEntry& l : data.ledgers[e].loot)
                    if (l.id == id)
                    {
                        expansion = e;
                        return &l;
                    }
            return nullptr;
        }

        std::string ItemName(uint32 item)
        {
            ItemTemplate const* proto = item ? sObjectMgr->GetItemTemplate(item) : nullptr;
            return proto ? proto->Name1 : "GP change";
        }

        void Effort(uint32 guildId, uint8 expansion, ObjectGuid::LowType guid, Member& m, uint32 mapId, uint32 instanceId,
            EffortType type, int32 amount)
        {
            CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
            uint32 const now = Now();
            bool const fits = !m.raids.empty() && (instanceId ? m.raids.front().instance == instanceId && m.raids.front().map == mapId
                : (now - m.raids.front().time < OFFICER_ATTACH || !m.raids.front().map));
            // The raid may not be the newest line: an officer's award, or another raid, can come in between.
            RaidEntry* line = fits ? &m.raids.front() : nullptr;
            if (!line && instanceId)
                for (RaidEntry& r : m.raids)
                    if (r.instance == instanceId && r.map == mapId)
                        line = &r;
            if (!line)
            {
                RaidEntry r;
                r.id = nextRaidId++;
                r.time = now;
                r.map = mapId;
                r.instance = instanceId;
                m.raids.push_front(r);
                line = &m.raids.front();
            }

            switch (type)
            {
                case EFFORT_BOSS:    ++line->bosses;   line->epBoss += amount;    break;
                case EFFORT_FIRST:   ++line->firsts;   line->epFirst += amount;   break;
                case EFFORT_ATTEMPT: ++line->attempts; line->epAttempt += amount; break;
                case EFFORT_TIME:    line->epTime += amount;    break;
                case EFFORT_OFFICER: line->epOfficer += amount; break;
            }
            SaveRaid(trans, guildId, expansion, guid, *line);
            TrimRaids(trans, m);
            SaveMember(trans, guildId, expansion, guid, m);
            CharacterDatabase.CommitTransaction(trans);
            SumEffort(m);
            NotifyChanged(guildId);
        }

        void RemoveLoot(uint32 guildId, uint8 expansion, uint32 id)
        {
            Ledger& ledger = guilds[guildId].ledgers[expansion];
            auto itr = std::find_if(ledger.loot.begin(), ledger.loot.end(), [id](LootEntry const& l) { return l.id == id; });
            if (itr == ledger.loot.end())
                return;
            ObjectGuid::LowType const winner = itr->winner;
            ledger.loot.erase(itr);
            CharacterDatabase.Execute("DELETE FROM `mod_playerbot_epgp_loot` WHERE `id` = {}", id);
            SumGear(ledger, winner);
        }

        void StoreLoot(uint32 guildId, uint8 expansion, LootEntry const& entry)
        {
            CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
            SaveLoot(trans, guildId, expansion, entry);
            TrimLoot(trans, guildId, expansion, guilds[guildId].ledgers[expansion]);
            CharacterDatabase.CommitTransaction(trans);
        }

        uint32 WeekOf(uint32 time)
        {
            // Weeks since the first Wednesday of 1970: raids reset on Wednesdays by default.
            return (time + DAY) / WEEK;
        }
    }

    void LoadLedgers()
    {
        uint32 const start = getMSTime();
        guilds.clear();
        uint32 members = 0, items = 0;

        if (QueryResult result = CharacterDatabase.Query("SELECT `guildid`, `approval`, `decay_week` FROM `mod_playerbot_epgp_guild`"))
            do
            {
                Field* f = result->Fetch();
                GuildData& data = guilds[f[0].Get<uint32>()];
                data.approval = std::min<uint8>(f[1].Get<uint8>(), APPROVAL_EPIC);
                data.decayWeek = f[2].Get<uint32>();
            } while (result->NextRow());

        auto known = [](uint32 guildId) -> GuildData& { return GetGuildData(guildId); };

        if (QueryResult result = CharacterDatabase.Query("SELECT `guildid`, `expansion`, `guid`, `category`, `ep_earlier`, "
            "`raids_earlier`, `gp_earlier`, `items_earlier` FROM `mod_playerbot_epgp_member`"))
            do
            {
                Field* f = result->Fetch();
                uint8 const expansion = f[1].Get<uint8>();
                if (expansion >= MAX_EXPANSION)
                    continue;
                Member& m = known(f[0].Get<uint32>()).ledgers[expansion].members[f[2].Get<uint32>()];
                m.category = Category(std::min<uint8>(f[3].Get<uint8>(), CATEGORY_RANDOM));
                m.epEarlier = f[4].Get<int32>();
                m.raidsEarlier = f[5].Get<uint32>();
                m.gpEarlier = f[6].Get<int32>();
                m.itemsEarlier = f[7].Get<uint32>();
                ++members;
            } while (result->NextRow());

        if (QueryResult result = CharacterDatabase.Query("SELECT `id`, `guildid`, `expansion`, `guid`, `time`, `map`, `instance`, "
            "`bosses`, `firsts`, `attempts`, `ep_boss`, `ep_first`, `ep_attempt`, `ep_time`, `ep_officer` "
            "FROM `mod_playerbot_epgp_raid` ORDER BY `id` DESC"))
            do
            {
                Field* f = result->Fetch();
                RaidEntry r;
                r.id = f[0].Get<uint32>();
                nextRaidId = std::max(nextRaidId, r.id + 1);
                uint8 const expansion = f[2].Get<uint8>();
                if (expansion >= MAX_EXPANSION)
                    continue;
                r.time = f[4].Get<uint32>();
                r.map = f[5].Get<uint32>();
                r.instance = f[6].Get<uint32>();
                r.bosses = f[7].Get<uint32>();
                r.firsts = f[8].Get<uint32>();
                r.attempts = f[9].Get<uint32>();
                r.epBoss = f[10].Get<int32>();
                r.epFirst = f[11].Get<int32>();
                r.epAttempt = f[12].Get<int32>();
                r.epTime = f[13].Get<int32>();
                r.epOfficer = f[14].Get<int32>();
                known(f[1].Get<uint32>()).ledgers[expansion].members[f[3].Get<uint32>()].raids.push_back(r);
            } while (result->NextRow());

        if (QueryResult result = CharacterDatabase.Query("SELECT `id`, `guildid`, `expansion`, `time`, `winner`, `item`, `map`, "
            "`difficulty`, `source`, `kind`, `gp`, `pr`, `bids` FROM `mod_playerbot_epgp_loot` ORDER BY `id` DESC"))
            do
            {
                Field* f = result->Fetch();
                LootEntry l;
                l.id = f[0].Get<uint32>();
                nextLootId = std::max(nextLootId, l.id + 1);
                uint8 const expansion = f[2].Get<uint8>();
                if (expansion >= MAX_EXPANSION)
                    continue;
                l.time = f[3].Get<uint32>();
                l.winner = f[4].Get<uint32>();
                l.item = f[5].Get<uint32>();
                l.map = f[6].Get<uint32>();
                l.difficulty = f[7].Get<uint8>();
                l.source = f[8].Get<std::string>();
                l.kind = BidKind(std::min<uint8>(f[9].Get<uint8>(), BID_ADJUSTMENT));
                l.gp = f[10].Get<int32>();
                l.pr = f[11].Get<float>();
                l.bids = BidsFromText(f[12].Get<std::string>());
                known(f[1].Get<uint32>()).ledgers[expansion].loot.push_back(std::move(l));
                ++items;
            } while (result->NextRow());

        if (QueryResult result = CharacterDatabase.Query("SELECT `guildid`, `encounter`, `first_kill`, `last_kill`, `kills`, `attempts` "
            "FROM `mod_playerbot_epgp_boss`"))
            do
            {
                Field* f = result->Fetch();
                BossRecord& b = known(f[0].Get<uint32>()).bosses[f[1].Get<uint32>()];
                b.firstKill = f[2].Get<uint32>();
                b.lastKill = f[3].Get<uint32>();
                b.kills = f[4].Get<uint32>();
                b.attempts = f[5].Get<uint32>();
            } while (result->NextRow());

        for (auto& [guildId, data] : guilds)
            for (Ledger& ledger : data.ledgers)
            {
                // One pass over the log instead of one per member.
                for (auto& [guid, m] : ledger.members)
                {
                    SumEffort(m);
                    m.gp = m.gpEarlier;
                    m.itemCount = m.itemsEarlier;
                }
                for (LootEntry const& l : ledger.loot)
                {
                    auto itr = ledger.members.find(l.winner);
                    if (itr == ledger.members.end())
                        continue;
                    itr->second.gp += l.gp;
                    itr->second.itemCount += l.item ? 1 : 0;
                }
            }

        LOG_INFO("server.loading", ">> mod-playerbot-epgp: loaded {} ledger entries and {} items for {} guilds in {} ms",
            members, items, guilds.size(), GetMSTimeDiffToNow(start));
    }

    GuildData& GetGuildData(uint32 guildId)
    {
        auto [itr, inserted] = guilds.try_emplace(guildId);
        if (inserted)
            itr->second.approval = uint8(GetConfig().approval);
        return itr->second;
    }

    void ForgetGuild(uint32 guildId)
    {
        guilds.erase(guildId);
        undos.erase(guildId);
        for (char const* table : { "guild", "member", "raid", "loot", "boss" })
            CharacterDatabase.Execute("DELETE FROM `mod_playerbot_epgp_{}` WHERE `guildid` = {}", table, guildId);
    }

    // Weekly decay, off by default: takes the same share off everyone's EP and GP. It comes out of the
    // "earlier" figures, so the lines of recent raids and items keep showing what they really gave.
    void ApplyDecay()
    {
        uint32 const percent = GetConfig().decayPercent;
        if (!percent)
            return;
        uint32 const week = WeekOf(Now());
        for (auto& [guildId, data] : guilds)
        {
            if (data.decayWeek == week)
                continue;
            uint32 const weeks = data.decayWeek ? std::min<uint32>(week - data.decayWeek, 52) : 0;
            data.decayWeek = week;
            SaveGuild(guildId, data);
            if (!weeks)
                continue;
            float const lost = 1.0f - std::pow(1.0f - percent / 100.0f, float(weeks));
            CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
            for (uint8 e = 0; e < MAX_EXPANSION; ++e)
                for (auto& [guid, m] : data.ledgers[e].members)
                {
                    m.epEarlier -= int32(std::lround(std::max(0, m.ep) * lost));
                    m.gpEarlier -= int32(std::lround(std::max(0, m.gp) * lost));
                    SaveMember(trans, guildId, e, guid, m);
                    SumEffort(m);
                    SumGear(data.ledgers[e], guid);
                }
            CharacterDatabase.CommitTransaction(trans);
            NotifyChanged(guildId);
        }
    }

    float Priority(Member const& m)
    {
        // Officers can take more away than there is: neither side goes below nothing.
        return float(std::max(0, m.ep)) / float(std::max<int32>(1, int32(GetConfig().baseGP) + std::max(0, m.gp)));
    }

    float GetPriority(uint32 guildId, uint8 expansion, ObjectGuid::LowType guid)
    {
        auto data = guilds.find(guildId);
        if (data == guilds.end() || expansion >= MAX_EXPANSION)
            return 0.0f;
        auto const& members = data->second.ledgers[expansion].members;
        auto m = members.find(guid);
        return m != members.end() ? Priority(m->second) : 0.0f;
    }

    void AddEffort(uint32 guildId, uint8 expansion, ObjectGuid::LowType guid, Category category, uint32 mapId, uint32 instanceId,
        EffortType type, int32 amount)
    {
        if (expansion >= MAX_EXPANSION || (!amount && type != EFFORT_BOSS))
            return;
        Member& m = GetGuildData(guildId).ledgers[expansion].members[guid];
        m.category = category;
        Effort(guildId, expansion, guid, m, mapId, instanceId, type, amount);
    }

    void AddLoot(uint32 guildId, uint8 expansion, LootEntry entry, Category category)
    {
        if (expansion >= MAX_EXPANSION)
            return;
        Ledger& ledger = GetGuildData(guildId).ledgers[expansion];
        entry.id = nextLootId++;
        entry.time = Now();
        ObjectGuid::LowType const winner = entry.winner;
        Member& m = ledger.members[winner];
        m.category = category;
        ledger.loot.push_front(entry);
        {
            CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
            SaveMember(trans, guildId, expansion, winner, m);
            CharacterDatabase.CommitTransaction(trans);
        }
        StoreLoot(guildId, expansion, entry);
        SumGear(ledger, winner);
        NotifyChanged(guildId);
    }

    void SaveBoss(uint32 guildId, uint32 encounter)
    {
        BossRecord const& b = GetGuildData(guildId).bosses[encounter];
        CharacterDatabase.Execute("REPLACE INTO `mod_playerbot_epgp_boss` (`guildid`, `encounter`, `first_kill`, `last_kill`, `kills`, `attempts`) "
            "VALUES ({}, {}, {}, {}, {}, {})", guildId, encounter, b.firstKill, b.lastKill, b.kills, b.attempts);
        NotifyChanged(guildId);
    }

    void SetApproval(uint32 guildId, uint8 approval)
    {
        GuildData& data = GetGuildData(guildId);
        data.approval = std::min<uint8>(approval, APPROVAL_EPIC);
        SaveGuild(guildId, data);
        NotifyChanged(guildId);
    }

    // --- officers -----------------------------------------------------------------------------------

    std::string OfficerEP(uint32 guildId, uint8 expansion, ObjectGuid::LowType guid, int32 amount)
    {
        if (expansion >= MAX_EXPANSION || !amount)
            return "";
        Member& m = GetGuildData(guildId).ledgers[expansion].members[guid];
        Effort(guildId, expansion, guid, m, 0, 0, EFFORT_OFFICER, amount);
        Undo undo{ expansion, guid, Undo::EFFORT };
        undo.amount = -amount;
        Remember(guildId, std::move(undo));
        return Acore::StringFormat("{}: {}{} EP, now {} EP.", NameOf(guid), amount > 0 ? "+" : "", amount, m.ep);
    }

    std::string OfficerGP(uint32 guildId, uint8 expansion, ObjectGuid::LowType guid, int32 amount)
    {
        if (expansion >= MAX_EXPANSION || !amount)
            return "";
        LootEntry entry;
        entry.winner = guid;
        entry.kind = BID_ADJUSTMENT;
        entry.gp = amount;
        entry.pr = GetPriority(guildId, expansion, guid);
        Category const category = GetGuildData(guildId).ledgers[expansion].members[guid].category;
        AddLoot(guildId, expansion, entry, category);
        Undo undo{ expansion, guid, Undo::LOOT_REMOVE };
        undo.loot.id = nextLootId - 1;
        Remember(guildId, std::move(undo));
        return Acore::StringFormat("{}: {}{} GP, now {} GP.", NameOf(guid), amount > 0 ? "+" : "", amount,
            int32(GetConfig().baseGP) + guilds[guildId].ledgers[expansion].members[guid].gp);
    }

    // Starts a member over in this expansion. Its lines stay in the loot log at 0 GP, so the log still
    // says who got what.
    std::string OfficerReset(uint32 guildId, uint8 expansion, ObjectGuid::LowType guid)
    {
        if (expansion >= MAX_EXPANSION)
            return "";
        Ledger& ledger = GetGuildData(guildId).ledgers[expansion];
        auto itr = ledger.members.find(guid);
        if (itr == ledger.members.end())
            return "";
        for (LootEntry& l : ledger.loot)
            if (l.winner == guid)
                l.gp = 0;
        CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
        trans->Append("UPDATE `mod_playerbot_epgp_loot` SET `gp` = 0 WHERE `guildid` = {} AND `expansion` = {} AND `winner` = {}", guildId, expansion, guid);
        trans->Append("DELETE FROM `mod_playerbot_epgp_raid` WHERE `guildid` = {} AND `expansion` = {} AND `guid` = {}", guildId, expansion, guid);
        trans->Append("DELETE FROM `mod_playerbot_epgp_member` WHERE `guildid` = {} AND `expansion` = {} AND `guid` = {}", guildId, expansion, guid);
        CharacterDatabase.CommitTransaction(trans);
        ledger.members.erase(itr);
        // Older changes to this member would undo into a ledger that's gone.
        std::erase_if(undos[guildId], [&](Undo const& u) { return u.guid == guid && u.expansion == expansion; });
        NotifyChanged(guildId);
        return Acore::StringFormat("{} starts over with no EP and no GP.", NameOf(guid));
    }

    std::string OfficerUndo(uint32 guildId, uint8 expansion, ObjectGuid::LowType guid)
    {
        std::deque<Undo>& list = undos[guildId];
        auto itr = std::find_if(list.rbegin(), list.rend(), [&](Undo const& u) { return u.guid == guid && u.expansion == expansion; });
        if (itr == list.rend())
            return "";
        Undo undo = std::move(*itr);
        list.erase(std::next(itr).base());

        GuildData& data = GetGuildData(guildId);
        Ledger& ledger = data.ledgers[expansion];
        switch (undo.type)
        {
            case Undo::EFFORT:
                Effort(guildId, expansion, guid, ledger.members[guid], 0, 0, EFFORT_OFFICER, undo.amount);
                break;
            case Undo::LOOT_REMOVE:
                RemoveLoot(guildId, expansion, undo.loot.id);
                break;
            case Undo::LOOT_RESTORE:
            {
                // Moved points go back to who had them.
                uint8 e = expansion;
                LootEntry* current = FindLoot(data, undo.loot.id, e);
                if (!current)
                    return "";
                ObjectGuid::LowType const other = current->winner;
                *current = undo.loot;
                StoreLoot(guildId, e, undo.loot);
                SumGear(data.ledgers[e], other);
                SumGear(data.ledgers[e], undo.loot.winner);
                break;
            }
        }
        NotifyChanged(guildId);
        return Acore::StringFormat("Undid the last change to {}.", NameOf(guid));
    }

    std::string OfficerLootCost(uint32 guildId, uint32 lootId, int32 gp, bool offspec)
    {
        uint8 expansion = 0;
        GuildData& data = GetGuildData(guildId);
        LootEntry* l = FindLoot(data, lootId, expansion);
        if (!l)
            return "";
        if (offspec)
        {
            if (l->kind == BID_OFFSPEC || !l->item)
                return "";
            gp = int32(std::lround(l->gp * GetConfig().offspecPercent / 100.0f));
        }
        Undo undo{ expansion, l->winner, Undo::LOOT_RESTORE };
        undo.loot = *l;
        Remember(guildId, std::move(undo));
        l->gp = gp;
        if (offspec)
            l->kind = BID_OFFSPEC;
        LootEntry const copy = *l;
        StoreLoot(guildId, expansion, copy);
        SumGear(data.ledgers[expansion], copy.winner);
        NotifyChanged(guildId);
        return Acore::StringFormat("{} now costs {} {} GP.", ItemName(copy.item), NameOf(copy.winner), gp);
    }

    std::string OfficerLootMove(uint32 guildId, uint32 lootId, ObjectGuid::LowType to, int32 gp)
    {
        uint8 expansion = 0;
        GuildData& data = GetGuildData(guildId);
        LootEntry* l = FindLoot(data, lootId, expansion);
        if (!l || l->winner == to)
            return "";
        ObjectGuid::LowType const from = l->winner;
        // Undone from either member's menu entry in the log: the change is filed under who has it now.
        Undo undo{ expansion, to, Undo::LOOT_RESTORE };
        undo.loot = *l;
        Remember(guildId, std::move(undo));
        l->winner = to;
        l->gp = gp;
        LootEntry const copy = *l;
        Ledger& ledger = data.ledgers[expansion];
        {
            CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
            SaveMember(trans, guildId, expansion, to, ledger.members[to]);
            CharacterDatabase.CommitTransaction(trans);
        }
        StoreLoot(guildId, expansion, copy);
        SumGear(ledger, from);
        SumGear(ledger, to);
        NotifyChanged(guildId);
        return Acore::StringFormat("Moved {} ({} GP) from {} to {}.", ItemName(copy.item), gp, NameOf(from), NameOf(to));
    }
}
