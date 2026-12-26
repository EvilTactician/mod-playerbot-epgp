-- mod-playerbot-epgp: tier tokens and quest items from raids, priced as the item they become. The database
-- gives tokens no slot and often no real item level, so it's here.
--   slot: inventory type it's priced as, 255 = a piece of any slot
--   reward: the item it becomes, where that's always the same one
CREATE TABLE IF NOT EXISTS `mod_playerbot_epgp_token` (
    `item` INT UNSIGNED NOT NULL,
    `slot` TINYINT UNSIGNED NOT NULL,
    `item_level` SMALLINT UNSIGNED NOT NULL,
    `reward` INT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (`item`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

DELETE FROM `mod_playerbot_epgp_token`;
INSERT INTO `mod_playerbot_epgp_token` (`item`, `slot`, `item_level`, `reward`) VALUES
(17204, 17, 80, 17182), -- Eye of Sulfuras
(18422, 2, 74, 0), -- Head of Onyxia
(18423, 2, 74, 0), -- Head of Onyxia
(18563, 13, 80, 19019), -- Bindings of the Windseeker
(18564, 13, 80, 19019), -- Bindings of the Windseeker
(19002, 2, 83, 0), -- Head of Nefarian
(19003, 2, 83, 0), -- Head of Nefarian
(19716, 9, 61, 0), -- Primal Hakkari Bindings
(19717, 9, 61, 0), -- Primal Hakkari Armsplint
(19718, 9, 61, 0), -- Primal Hakkari Stanchion
(19719, 6, 61, 0), -- Primal Hakkari Girdle
(19720, 6, 61, 0), -- Primal Hakkari Sash
(19721, 3, 61, 0), -- Primal Hakkari Shawl
(19722, 5, 65, 0), -- Primal Hakkari Tabard
(19723, 5, 65, 0), -- Primal Hakkari Kossack
(19724, 5, 65, 0), -- Primal Hakkari Aegis
(19802, 12, 68, 0), -- Heart of Hakkar
(20886, 13, 70, 0), -- Qiraji Spiked Hilt
(20890, 17, 70, 0), -- Qiraji Ornate Hilt
(20926, 1, 81, 0), -- Vek'nilash's Circlet
(20927, 7, 81, 0), -- Ouro's Intact Hide
(20928, 3, 78, 0), -- Qiraji Bindings of Command
(20929, 5, 88, 0), -- Carapace of the Old God
(20930, 1, 81, 0), -- Vek'lor's Diadem
(20931, 7, 81, 0), -- Skin of the Great Sandworm
(20932, 3, 78, 0), -- Qiraji Bindings of Dominance
(20933, 5, 88, 0), -- Husk of the Old God
(21220, 2, 70, 0), -- Head of Ossirian the Unscarred
(21221, 2, 88, 0), -- Eye of C'Thun
(21232, 13, 79, 0), -- Imperial Qiraji Armaments
(21237, 17, 79, 0), -- Imperial Qiraji Regalia
(22349, 5, 92, 0), -- Desecrated Breastplate
(22350, 5, 92, 0), -- Desecrated Tunic
(22351, 5, 92, 0), -- Desecrated Robe
(22352, 7, 88, 0), -- Desecrated Legplates
(22353, 1, 88, 0), -- Desecrated Helmet
(22354, 3, 86, 0), -- Desecrated Pauldrons
(22355, 9, 88, 0), -- Desecrated Bracers
(22356, 6, 88, 0), -- Desecrated Waistguard
(22357, 10, 88, 0), -- Desecrated Gauntlets
(22358, 8, 86, 0), -- Desecrated Sabatons
(22359, 7, 88, 0), -- Desecrated Legguards
(22360, 1, 88, 0), -- Desecrated Headpiece
(22361, 3, 86, 0), -- Desecrated Spaulders
(22362, 9, 88, 0), -- Desecrated Wristguards
(22363, 6, 88, 0), -- Desecrated Girdle
(22364, 10, 88, 0), -- Desecrated Handguards
(22365, 8, 86, 0), -- Desecrated Boots
(22366, 7, 88, 0), -- Desecrated Leggings
(22367, 1, 88, 0), -- Desecrated Circlet
(22368, 3, 86, 0), -- Desecrated Shoulderpads
(22369, 9, 88, 0), -- Desecrated Bindings
(22370, 6, 88, 0), -- Desecrated Belt
(22371, 10, 88, 0), -- Desecrated Gloves
(22372, 8, 86, 0), -- Desecrated Sandals
(22520, 12, 90, 0), -- The Phylactery of Kel'Thuzad
(29753, 5, 120, 0), -- Chestguard of the Fallen Defender
(29754, 5, 120, 0), -- Chestguard of the Fallen Champion
(29755, 5, 120, 0), -- Chestguard of the Fallen Hero
(29756, 10, 120, 0), -- Gloves of the Fallen Hero
(29757, 10, 120, 0), -- Gloves of the Fallen Champion
(29758, 10, 120, 0), -- Gloves of the Fallen Defender
(29759, 1, 120, 0), -- Helm of the Fallen Hero
(29760, 1, 120, 0), -- Helm of the Fallen Champion
(29761, 1, 120, 0), -- Helm of the Fallen Defender
(29762, 3, 120, 0), -- Pauldrons of the Fallen Hero
(29763, 3, 120, 0), -- Pauldrons of the Fallen Champion
(29764, 3, 120, 0), -- Pauldrons of the Fallen Defender
(29765, 7, 120, 0), -- Leggings of the Fallen Hero
(29766, 7, 120, 0), -- Leggings of the Fallen Champion
(29767, 7, 120, 0), -- Leggings of the Fallen Defender
(30236, 5, 133, 0), -- Chestguard of the Vanquished Champion
(30237, 5, 133, 0), -- Chestguard of the Vanquished Defender
(30238, 5, 133, 0), -- Chestguard of the Vanquished Hero
(30239, 10, 133, 0), -- Gloves of the Vanquished Champion
(30240, 10, 133, 0), -- Gloves of the Vanquished Defender
(30241, 10, 133, 0), -- Gloves of the Vanquished Hero
(30242, 1, 133, 0), -- Helm of the Vanquished Champion
(30243, 1, 133, 0), -- Helm of the Vanquished Defender
(30244, 1, 133, 0), -- Helm of the Vanquished Hero
(30245, 7, 133, 0), -- Leggings of the Vanquished Champion
(30246, 7, 133, 0), -- Leggings of the Vanquished Defender
(30247, 7, 133, 0), -- Leggings of the Vanquished Hero
(30248, 3, 133, 0), -- Pauldrons of the Vanquished Champion
(30249, 3, 133, 0), -- Pauldrons of the Vanquished Defender
(30250, 3, 133, 0), -- Pauldrons of the Vanquished Hero
(31089, 5, 146, 0), -- Chestguard of the Forgotten Conqueror
(31090, 5, 146, 0), -- Chestguard of the Forgotten Vanquisher
(31091, 5, 146, 0), -- Chestguard of the Forgotten Protector
(31092, 10, 146, 0), -- Gloves of the Forgotten Conqueror
(31093, 10, 146, 0), -- Gloves of the Forgotten Vanquisher
(31094, 10, 146, 0), -- Gloves of the Forgotten Protector
(31095, 1, 146, 0), -- Helm of the Forgotten Protector
(31096, 1, 146, 0), -- Helm of the Forgotten Vanquisher
(31097, 1, 146, 0), -- Helm of the Forgotten Conqueror
(31098, 7, 146, 0), -- Leggings of the Forgotten Conqueror
(31099, 7, 146, 0), -- Leggings of the Forgotten Vanquisher
(31100, 7, 146, 0), -- Leggings of the Forgotten Protector
(31101, 3, 146, 0), -- Pauldrons of the Forgotten Conqueror
(31102, 3, 146, 0), -- Pauldrons of the Forgotten Vanquisher
(31103, 3, 146, 0), -- Pauldrons of the Forgotten Protector
(32385, 11, 125, 0), -- Magtheridon's Head
(32386, 11, 125, 0), -- Magtheridon's Head
(32405, 2, 138, 0), -- Verdant Sphere
(34848, 9, 154, 0), -- Bracers of the Forgotten Conqueror
(34851, 9, 154, 0), -- Bracers of the Forgotten Protector
(34852, 9, 154, 0), -- Bracers of the Forgotten Vanquisher
(34853, 6, 154, 0), -- Belt of the Forgotten Conqueror
(34854, 6, 154, 0), -- Belt of the Forgotten Protector
(34855, 6, 154, 0), -- Belt of the Forgotten Vanquisher
(34856, 8, 154, 0), -- Boots of the Forgotten Conqueror
(34857, 8, 154, 0), -- Boots of the Forgotten Protector
(34858, 8, 154, 0), -- Boots of the Forgotten Vanquisher
(40610, 5, 200, 0), -- Chestguard of the Lost Conqueror
(40611, 5, 200, 0), -- Chestguard of the Lost Protector
(40612, 5, 200, 0), -- Chestguard of the Lost Vanquisher
(40613, 10, 200, 0), -- Gloves of the Lost Conqueror
(40614, 10, 200, 0), -- Gloves of the Lost Protector
(40615, 10, 200, 0), -- Gloves of the Lost Vanquisher
(40616, 1, 200, 0), -- Helm of the Lost Conqueror
(40617, 1, 200, 0), -- Helm of the Lost Protector
(40618, 1, 200, 0), -- Helm of the Lost Vanquisher
(40619, 7, 200, 0), -- Leggings of the Lost Conqueror
(40620, 7, 200, 0), -- Leggings of the Lost Protector
(40621, 7, 200, 0), -- Leggings of the Lost Vanquisher
(40622, 3, 200, 0), -- Spaulders of the Lost Conqueror
(40623, 3, 200, 0), -- Spaulders of the Lost Protector
(40624, 3, 200, 0), -- Spaulders of the Lost Vanquisher
(40625, 5, 213, 0), -- Breastplate of the Lost Conqueror
(40626, 5, 213, 0), -- Breastplate of the Lost Protector
(40627, 5, 213, 0), -- Breastplate of the Lost Vanquisher
(40628, 10, 213, 0), -- Gauntlets of the Lost Conqueror
(40629, 10, 213, 0), -- Gauntlets of the Lost Protector
(40630, 10, 213, 0), -- Gauntlets of the Lost Vanquisher
(40631, 1, 213, 0), -- Crown of the Lost Conqueror
(40632, 1, 213, 0), -- Crown of the Lost Protector
(40633, 1, 213, 0), -- Crown of the Lost Vanquisher
(40634, 7, 213, 0), -- Legplates of the Lost Conqueror
(40635, 7, 213, 0), -- Legplates of the Lost Protector
(40636, 7, 213, 0), -- Legplates of the Lost Vanquisher
(40637, 3, 213, 0), -- Mantle of the Lost Conqueror
(40638, 3, 213, 0), -- Mantle of the Lost Protector
(40639, 3, 213, 0), -- Mantle of the Lost Vanquisher
(44569, 2, 213, 44582), -- Key to the Focusing Iris
(44577, 2, 226, 44581), -- Heroic Key to the Focusing Iris
(45632, 5, 226, 0), -- Breastplate of the Wayward Conqueror
(45633, 5, 226, 0), -- Breastplate of the Wayward Protector
(45634, 5, 226, 0), -- Breastplate of the Wayward Vanquisher
(45635, 5, 219, 0), -- Chestguard of the Wayward Conqueror
(45636, 5, 219, 0), -- Chestguard of the Wayward Protector
(45637, 5, 219, 0), -- Chestguard of the Wayward Vanquisher
(45638, 1, 226, 0), -- Crown of the Wayward Conqueror
(45639, 1, 226, 0), -- Crown of the Wayward Protector
(45640, 1, 226, 0), -- Crown of the Wayward Vanquisher
(45641, 10, 226, 0), -- Gauntlets of the Wayward Conqueror
(45642, 10, 226, 0), -- Gauntlets of the Wayward Protector
(45643, 10, 226, 0), -- Gauntlets of the Wayward Vanquisher
(45644, 10, 219, 0), -- Gloves of the Wayward Conqueror
(45645, 10, 219, 0), -- Gloves of the Wayward Protector
(45646, 10, 219, 0), -- Gloves of the Wayward Vanquisher
(45647, 1, 219, 0), -- Helm of the Wayward Conqueror
(45648, 1, 219, 0), -- Helm of the Wayward Protector
(45649, 1, 219, 0), -- Helm of the Wayward Vanquisher
(45650, 7, 219, 0), -- Leggings of the Wayward Conqueror
(45651, 7, 219, 0), -- Leggings of the Wayward Protector
(45652, 7, 219, 0), -- Leggings of the Wayward Vanquisher
(45653, 7, 226, 0), -- Legplates of the Wayward Conqueror
(45654, 7, 226, 0), -- Legplates of the Wayward Protector
(45655, 7, 226, 0), -- Legplates of the Wayward Vanquisher
(45656, 3, 226, 0), -- Mantle of the Wayward Conqueror
(45657, 3, 226, 0), -- Mantle of the Wayward Protector
(45658, 3, 226, 0), -- Mantle of the Wayward Vanquisher
(45659, 3, 219, 0), -- Spaulders of the Wayward Conqueror
(45660, 3, 219, 0), -- Spaulders of the Wayward Protector
(45661, 3, 219, 0), -- Spaulders of the Wayward Vanquisher
(46052, 11, 226, 0), -- Reply-Code Alpha
(46053, 11, 239, 0), -- Reply-Code Alpha
(47242, 255, 245, 0), -- Trophy of the Crusade
(47557, 255, 258, 0), -- Regalia of the Grand Conqueror
(47558, 255, 258, 0), -- Regalia of the Grand Protector
(47559, 255, 258, 0), -- Regalia of the Grand Vanquisher
(49643, 2, 245, 0), -- Head of Onyxia
(49644, 2, 245, 0), -- Head of Onyxia
(52025, 255, 264, 0), -- Vanquisher's Mark of Sanctification
(52026, 255, 264, 0), -- Protector's Mark of Sanctification
(52027, 255, 264, 0), -- Conqueror's Mark of Sanctification
(52028, 255, 277, 0), -- Vanquisher's Mark of Sanctification
(52029, 255, 277, 0), -- Protector's Mark of Sanctification
(52030, 255, 277, 0); -- Conqueror's Mark of Sanctification
