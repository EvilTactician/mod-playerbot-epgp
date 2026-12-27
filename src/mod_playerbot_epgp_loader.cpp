/*
 * mod-playerbot-epgp loader.
 *
 * AzerothCore looks up a loader symbol derived from the module's folder name: for folder
 * "mod-playerbot-epgp" that symbol is exactly "Addmod_playerbot_epgpScripts". If you clone the repo
 * under a different folder name, rename this function to match.
 *
 * Released under the MIT License.
 */

void AddPlayerbotEPGPAddonScripts();
void AddPlayerbotEPGPLootScripts();
void AddPlayerbotEPGPRaidScripts();

void Addmod_playerbot_epgpScripts()
{
    AddPlayerbotEPGPAddonScripts();
    AddPlayerbotEPGPLootScripts();
    AddPlayerbotEPGPRaidScripts();
}
