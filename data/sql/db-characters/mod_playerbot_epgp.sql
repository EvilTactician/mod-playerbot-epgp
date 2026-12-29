-- mod-playerbot-epgp: every guild's ledger, one per expansion (0 Classic, 1 The Burning Crusade, 2 Wrath).
-- Totals are never stored: they're the sum of the raid and loot lines, plus the "earlier" columns for lines
-- that were dropped to keep these tables small.

CREATE TABLE IF NOT EXISTS `mod_playerbot_epgp_guild` (
    `guildid` INT UNSIGNED NOT NULL,
    `approval` TINYINT UNSIGNED NOT NULL DEFAULT 1 COMMENT '0 off, 1 legendary or better, 2 epic or better',
    `decay_week` INT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (`guildid`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS `mod_playerbot_epgp_member` (
    `guildid` INT UNSIGNED NOT NULL,
    `expansion` TINYINT UNSIGNED NOT NULL,
    `guid` INT UNSIGNED NOT NULL,
    `category` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '0 player, 1 altbot, 2 random bot',
    `ep_earlier` INT NOT NULL DEFAULT 0,
    `raids_earlier` INT UNSIGNED NOT NULL DEFAULT 0,
    `gp_earlier` INT NOT NULL DEFAULT 0,
    `items_earlier` INT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (`guildid`, `expansion`, `guid`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS `mod_playerbot_epgp_raid` (
    `id` INT UNSIGNED NOT NULL,
    `guildid` INT UNSIGNED NOT NULL,
    `expansion` TINYINT UNSIGNED NOT NULL,
    `guid` INT UNSIGNED NOT NULL,
    `time` INT UNSIGNED NOT NULL,
    `map` INT UNSIGNED NOT NULL COMMENT '0 for an officer''s award outside a raid',
    `instance` INT UNSIGNED NOT NULL,
    `bosses` INT UNSIGNED NOT NULL DEFAULT 0,
    `firsts` INT UNSIGNED NOT NULL DEFAULT 0,
    `attempts` INT UNSIGNED NOT NULL DEFAULT 0,
    `ep_boss` INT NOT NULL DEFAULT 0,
    `ep_first` INT NOT NULL DEFAULT 0,
    `ep_attempt` INT NOT NULL DEFAULT 0,
    `ep_time` INT NOT NULL DEFAULT 0,
    `ep_officer` INT NOT NULL DEFAULT 0,
    PRIMARY KEY (`id`),
    KEY `member` (`guildid`, `expansion`, `guid`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS `mod_playerbot_epgp_loot` (
    `id` INT UNSIGNED NOT NULL,
    `guildid` INT UNSIGNED NOT NULL,
    `expansion` TINYINT UNSIGNED NOT NULL,
    `time` INT UNSIGNED NOT NULL,
    `winner` INT UNSIGNED NOT NULL,
    `item` INT UNSIGNED NOT NULL COMMENT '0 for an officer''s GP change',
    `map` INT UNSIGNED NOT NULL,
    `difficulty` TINYINT UNSIGNED NOT NULL DEFAULT 255 COMMENT '0 or 2: 10 players, 1 or 3: 25 (Wrath), 255 not known',
    `source` VARCHAR(100) NOT NULL DEFAULT '',
    `kind` TINYINT UNSIGNED NOT NULL COMMENT '0 main spec, 1 best in slot, 2 off-spec, 3 adjustment',
    `gp` INT NOT NULL,
    `pr` FLOAT NOT NULL DEFAULT 0,
    `bids` TEXT NOT NULL,
    PRIMARY KEY (`id`),
    KEY `guild` (`guildid`, `expansion`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS `mod_playerbot_epgp_boss` (
    `guildid` INT UNSIGNED NOT NULL,
    `encounter` INT UNSIGNED NOT NULL,
    `first_kill` INT UNSIGNED NOT NULL DEFAULT 0,
    `last_kill` INT UNSIGNED NOT NULL DEFAULT 0,
    `kills` INT UNSIGNED NOT NULL DEFAULT 0,
    `attempts` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'before the first kill',
    PRIMARY KEY (`guildid`, `encounter`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

-- What each raid lockout has already paid, so a restart can't pay a boss twice.
CREATE TABLE IF NOT EXISTS `mod_playerbot_epgp_lockout` (
    `instance` INT UNSIGNED NOT NULL,
    `encounter` INT UNSIGNED NOT NULL,
    `killed` TINYINT UNSIGNED NOT NULL DEFAULT 0,
    `attempts` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'attempts that gave EP',
    PRIMARY KEY (`instance`, `encounter`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

-- Won items a bot's full bags sent to its mailbox: bots never open mail, so the module fetches these.
CREATE TABLE IF NOT EXISTS `mod_playerbot_epgp_mailed` (
    `guid` INT UNSIGNED NOT NULL,
    `item` INT UNSIGNED NOT NULL,
    PRIMARY KEY (`guid`, `item`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;
