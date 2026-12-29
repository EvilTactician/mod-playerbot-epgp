-- Run on the characters database to remove everything mod-playerbot-epgp stored there.
DROP TABLE IF EXISTS `mod_playerbot_epgp_guild`, `mod_playerbot_epgp_member`, `mod_playerbot_epgp_raid`,
    `mod_playerbot_epgp_loot`, `mod_playerbot_epgp_boss`, `mod_playerbot_epgp_lockout`, `mod_playerbot_epgp_mailed`;
-- So the server creates the tables again if you ever reinstall the module.
DELETE FROM `updates` WHERE `name` IN ('mod_playerbot_epgp.sql', 'mod_playerbot_epgp_loot_difficulty.sql');
