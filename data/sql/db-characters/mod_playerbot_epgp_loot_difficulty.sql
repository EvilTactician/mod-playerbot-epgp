-- mod-playerbot-epgp 0.8.3: the raid's difficulty with every item won, so 10 and 25 player loot can be told apart.
-- Does nothing when the column is already there.
SET @epgp_sql = IF((SELECT COUNT(*) FROM `information_schema`.`COLUMNS` WHERE `TABLE_SCHEMA` = DATABASE()
        AND `TABLE_NAME` = 'mod_playerbot_epgp_loot' AND `COLUMN_NAME` = 'difficulty') = 0,
    'ALTER TABLE `mod_playerbot_epgp_loot` ADD COLUMN `difficulty` TINYINT UNSIGNED NOT NULL DEFAULT 255 COMMENT ''0 or 2: 10 players, 1 or 3: 25 (Wrath), 255 not known'' AFTER `map`',
    'DO 0');
PREPARE `epgp_stmt` FROM @epgp_sql;
EXECUTE `epgp_stmt`;
DEALLOCATE PREPARE `epgp_stmt`;
