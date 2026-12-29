-- Run on the world database to remove everything mod-playerbot-epgp stored there.
DROP TABLE IF EXISTS `mod_playerbot_epgp_token`, `mod_playerbot_epgp_bis`;
-- So the server creates the tables again if you ever reinstall the module.
DELETE FROM `updates` WHERE `name` IN ('mod_playerbot_epgp_token.sql', 'mod_playerbot_epgp_bis.sql');
