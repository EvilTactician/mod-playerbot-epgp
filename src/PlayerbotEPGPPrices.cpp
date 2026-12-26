/*
 * mod-playerbot-epgp: what an item costs, and who it is best in slot for.
 *
 * GP follows the EPGP addon's Wrath formula: twice the price every 26 item levels, times a factor for the
 * slot. It is scaled so a head, chest or legs piece of each expansion's first raid tier costs 100.
 *
 * Best in slot comes from Journal: Gear Guide's lists for the end of each expansion, exported into
 * mod_playerbot_epgp_bis by tools/export_bis.py.
 *
 * Released under the MIT License.
 */

#include "PlayerbotEPGP.h"
#include "AiFactory.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "Field.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "QueryResult.h"
#include "Player.h"
#include "SharedDefines.h"
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace PlayerbotEPGP
{
    namespace
    {
        // Item levels of Tier 1, Tier 4 and Tier 7 (10 players).
        constexpr uint32 BASE_ITEM_LEVEL[MAX_EXPANSION] = { 66, 120, 200 };

        std::unordered_map<uint32, Token> tokens;
        std::unordered_set<uint64> bis;             // see Key
        std::unordered_set<uint64> bisTier;         // the set pieces among them, as the token they come from

        uint64 Key(uint32 item, uint8 classId, uint8 tree, uint8 expansion)
        {
            return uint64(item) << 16 | uint64(classId) << 8 | uint64(tree) << 4 | expansion;
        }

        // Talents that tell the second build of a tree from the first, as Journal: Gear Guide does. By their first rank.
        struct BuildTalent { uint8 classId, tree; uint32 spell; };
        constexpr BuildTalent BUILD_TALENTS[] =
        {
            { CLASS_WARRIOR, 1, 46917 },                        // Titan's Grip
            { CLASS_DEATH_KNIGHT, 0, 49145 },                   // Spell Deflection: a tank
            { CLASS_SHAMAN, 1, 30798 },                         // Dual Wield
            { CLASS_DRUID, 1, 57878 },                          // Natural Reaction: a bear
        };

        bool HasAnyRank(Player* player, uint32 firstRank)
        {
            TalentSpellPos const* pos = GetTalentSpellPos(firstRank);
            TalentEntry const* talent = pos ? sTalentStore.LookupEntry(pos->talent_id) : nullptr;
            return talent && std::any_of(talent->RankID.begin(), talent->RankID.end(),
                [&](uint32 spell) { return spell && player->HasTalent(spell, player->GetActiveSpec()); });
        }

        // The number a list goes by: its tree, or past those for the tree's second build.
        uint8 ListOf(uint8 tree, bool second) { return second ? tree + 3 : tree; }

        uint32 SlotOf(uint32 inventoryType)
        {
            return inventoryType == INVTYPE_ROBE ? uint32(INVTYPE_CHEST) : inventoryType;
        }

        uint64 TierKey(uint32 slot, uint32 itemLevel, uint8 classId, uint8 tree, uint8 expansion)
        {
            return Key(SlotOf(slot) << 12 | itemLevel, classId, tree, expansion);
        }

        bool AnyTierSlot(uint8 slot) { return slot == 255; }
    }

    uint32 BaseItemLevel(uint8 expansion)
    {
        return BASE_ITEM_LEVEL[std::min<uint8>(expansion, MAX_EXPANSION - 1)];
    }

    void LoadPrices()
    {
        tokens.clear();
        bis.clear();
        bisTier.clear();

        if (QueryResult result = WorldDatabase.Query("SELECT `item`, `slot`, `item_level`, `reward` FROM `mod_playerbot_epgp_token`"))
            do
            {
                Field* f = result->Fetch();
                tokens[f[0].Get<uint32>()] = { f[1].Get<uint8>(), f[2].Get<uint32>(), f[3].Get<uint32>() };
            } while (result->NextRow());

        if (QueryResult result = WorldDatabase.Query("SELECT `class`, `tree`, `build`, `expansion`, `item` FROM `mod_playerbot_epgp_bis`"))
            do
            {
                Field* f = result->Fetch();
                uint8 const classId = f[0].Get<uint8>(), tree = ListOf(f[1].Get<uint8>(), f[2].Get<uint8>() != 0), expansion = f[3].Get<uint8>();
                uint32 const item = f[4].Get<uint32>();
                bis.insert(Key(item, classId, tree, expansion));
                if (ItemTemplate const* proto = sObjectMgr->GetItemTemplate(item))
                    if (proto->ItemSet)
                        bisTier.insert(TierKey(proto->InventoryType, proto->ItemLevel, classId, tree, expansion));
            } while (result->NextRow());

        for (BuildTalent const& build : BUILD_TALENTS)
        {
            TalentSpellPos const* pos = GetTalentSpellPos(build.spell);
            TalentEntry const* talent = pos ? sTalentStore.LookupEntry(pos->talent_id) : nullptr;
            if (!talent || talent->TalentTab != GetTalentTabPages(build.classId)[build.tree])
                LOG_ERROR("module", "mod-playerbot-epgp: talent {} isn't in tree {} of class {}: that tree's best in slot lists can't be told apart",
                    build.spell, build.tree, build.classId);
        }

        LOG_INFO("server.loading", ">> mod-playerbot-epgp: loaded {} tokens and {} best in slot entries", tokens.size(), bis.size());
    }

    Token const* GetToken(uint32 itemId)
    {
        auto itr = tokens.find(itemId);
        return itr != tokens.end() ? &itr->second : nullptr;
    }

    bool IsEPGPItem(ItemTemplate const* proto)
    {
        if (!proto)
            return false;
        if (GetToken(proto->ItemId))
            return true;
        return proto->Quality >= ITEM_QUALITY_EPIC && proto->Quality <= ITEM_QUALITY_ARTIFACT &&
            (proto->Class == ITEM_CLASS_WEAPON || proto->Class == ITEM_CLASS_ARMOR) && SlotFactor(proto->InventoryType, 0, USE_NORMAL) > 0.0f;
    }

    uint8 ItemExpansion(ItemTemplate const* proto)
    {
        Token const* token = GetToken(proto->ItemId);
        uint32 const level = token ? token->itemLevel : proto->ItemLevel;
        return level < 100 ? 0 : level < 175 ? 1 : 2;
    }

    float SlotFactor(uint32 inventoryType, uint8 classId, Use use)
    {
        switch (inventoryType)
        {
            case 255:
            case INVTYPE_HEAD:
            case INVTYPE_CHEST:
            case INVTYPE_ROBE:
            case INVTYPE_LEGS:
                return 1.0f;
            case INVTYPE_SHOULDERS:
            case INVTYPE_HANDS:
            case INVTYPE_WAIST:
            case INVTYPE_FEET:
            case INVTYPE_TRINKET:
                return 0.75f;
            case INVTYPE_NECK:
            case INVTYPE_WRISTS:
            case INVTYPE_CLOAK:
            case INVTYPE_FINGER:
            case INVTYPE_WEAPONOFFHAND:
            case INVTYPE_HOLDABLE:
            case INVTYPE_RELIC:
                return 0.5f;
            case INVTYPE_SHIELD:
                return use == USE_TANK ? 1.5f : 0.5f;
            // A hunter fights with the ranged weapon; the melee one only carries stats.
            case INVTYPE_RANGED:
            case INVTYPE_RANGEDRIGHT:
            case INVTYPE_THROWN:
                return classId == CLASS_HUNTER ? 1.5f : 0.5f;
            case INVTYPE_2HWEAPON:
                return classId == CLASS_HUNTER || use == USE_OFFHAND ? 1.0f : 2.0f;
            case INVTYPE_WEAPON:
            case INVTYPE_WEAPONMAINHAND:
                return classId == CLASS_HUNTER || use != USE_NORMAL ? 0.5f : 1.5f;
            default:
                return 0.0f;
        }
    }

    uint32 GetCost(ItemTemplate const* proto, uint8 expansion, uint8 classId, Use use)
    {
        uint32 slot = proto->InventoryType, itemLevel = proto->ItemLevel;
        if (Token const* token = GetToken(proto->ItemId))
        {
            slot = token->slot;
            itemLevel = token->itemLevel;
        }
        double const cost = 100.0 * std::pow(2.0, (double(itemLevel) - BaseItemLevel(expansion)) / 26.0) *
            SlotFactor(slot, classId, use);
        return std::max<uint32>(1, uint32(std::lround(cost)));
    }

    uint8 BestInSlotList(Player* player)
    {
        uint8 const tree = AiFactory::GetPlayerSpecTab(player);
        for (BuildTalent const& build : BUILD_TALENTS)
            if (build.classId == player->getClass() && build.tree == tree)
                return ListOf(tree, HasAnyRank(player, build.spell));
        return tree;
    }

    bool IsBestInSlot(ItemTemplate const* proto, uint8 classId, uint8 list, uint8 expansion)
    {
        if (bis.contains(Key(proto->ItemId, classId, list, expansion)))
            return true;
        Token const* token = GetToken(proto->ItemId);
        if (!token)
            return false;
        if (token->reward)
            return bis.contains(Key(token->reward, classId, list, expansion));
        if (!(proto->AllowableClass & (1 << (classId - 1))))
            return false;
        if (!AnyTierSlot(token->slot))
            return bisTier.contains(TierKey(token->slot, token->itemLevel, classId, list, expansion));
        for (uint32 slot : { INVTYPE_HEAD, INVTYPE_SHOULDERS, INVTYPE_CHEST, INVTYPE_LEGS, INVTYPE_HANDS })
            if (bisTier.contains(TierKey(slot, token->itemLevel, classId, list, expansion)))
                return true;
        return false;
    }
}
