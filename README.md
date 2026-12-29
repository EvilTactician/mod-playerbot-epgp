# mod-playerbot-epgp 0.8.3

<div align="center">

![Interface Version](https://img.shields.io/badge/Interface-30300-blue)
![WoW Version](https://img.shields.io/badge/WoW-3.3.5a-orange)
[![Version](https://img.shields.io/badge/Version-0.8.3-green)](https://github.com/EvilTactician/mod-playerbot-epgp)
[![License](https://img.shields.io/badge/License-MIT-yellow)](LICENSE)

</div>

> [!NOTE]
> This module is in beta. Everything below works on my server, but it has only been tested with one player and
> a handful of bots, not yet in a full guild raid. A few unusual Wrath fights (Malygos, the Gunship Battle and
> Yogg-Saron) haven't been tried either. Expect the odd bug until v1.0.

EPGP loot for guild raids on [AzerothCore](https://www.azerothcore.org) (WotLK 3.3.5a) with
[mod-playerbots](https://github.com/mod-playerbots/mod-playerbots). Everyone in the raid, players,
altbots and random bots, earns Effort Points (EP) for bosses and pays Gear Points (GP) for the epics
they win. A contested item goes to the highest priority: EP divided by GP.

## Screenshots

<img alt="Raid Standings" src="screenshots/raid-standings.png" />
<details>
<summary>Click for more screenshots</summary>
  <img alt="The approval window and the bid list" src="screenshots/bids-and-approval.png" />
  <img alt="Loot Log" src="screenshots/loot-log.png" />
  <img alt="Raid Progress" src="screenshots/raid-progress.png" />
  <img alt="Officer menu in Raid Standings" src="screenshots/raid-standings-officer-menu.png" />
  <img alt="Officer menu in the Loot Log" src="screenshots/loot-log-officer-menu.png" />

</details>

## How it works

- **It's used when at least 5 characters in the raid, bots included, are in the same guild.** Other raids roll
  as usual. Both the number and everything below can be changed in the config.
- **Bosses give EP**: 100 for everyone in the raid (50 in four optional raids), double for the guild's first
  kill, and a little for a serious wipe on a boss the guild hasn't killed. Players get all of it, altbots
  90% and random bots 75%.
- **Epics and tier tokens cost GP**, by item level and slot. Everything else rolls as usual, though Need on an
  item for certain classes is only for those classes.
- **You bid with the game's own roll window**: Need is main spec, Greed is off-spec, for 25% of the price
  and only when nobody wants the item for their main spec.
  Need is only for items your class can use.
- **Bots bid by what they would wear.** The module asks playerbots whether the item is an upgrade and
  checks that its stats suit the bot's role. Playerbots' own need and greed settings don't matter here,
  and keep working as they are everywhere else.
- **Best in slot counts for more**: +50% priority on an item from the bidder's best in slot list for the
  end of that expansion.
- **The raid leader approves legendaries** (or every epic, or nothing), after seeing who wants them and once their
  own rolls are done.
- **An epic everyone passes on is kept for the raid leader**, for no GP, to trade to whoever has a use for it.
- **More time to choose**: 180 seconds in these raids, instead of the game's 60. `PlayerbotEPGP.Loot.OtherRollSeconds`
  does the same for all other group loot, and is off by default.
- **Bots from outside the guild** can fill a raid. They only win what no member wants, and have no points.
- **Each expansion has its own points**, starting from zero.
- **A won item doesn't get lost to full bags**: when the core mails it to a bot, the module puts it in the
  bot's bags as soon as there's room. Set `LFG.MailItemOnFullInventory = 4` in `worldserver.conf` so raid
  items are mailed; without it they wait on the corpse for the winner.

Everything runs on the core's group loot, without core changes. Use Group Loot in the raid. If the module
is turned off, rolls simply go back to normal.

## Requirements

- AzerothCore with [mod-playerbots](https://github.com/mod-playerbots/mod-playerbots)
- The **PlayerbotEPGP** addon in this repo, for the live bid list, the approval window and GP on item
  tooltips. Without it the module still works, and says who won in chat.
- [DragonUI](https://github.com/EvilTactician/wow-addon-DragonUI) 3.3.0 or newer for the guild window's Raid Standings,
  Loot Log and Raid Progress tabs, and the officers' menus in them.

It works with [mod-individual-progression](https://github.com/Grimfeather/mod-individual-progression) (the
raids are listed with what opens them) and [mod-guild-levels](https://github.com/EvilTactician/mod-guild-levels),
and needs neither.

## Installation

You need the [mod-playerbots version of AzerothCore](https://github.com/mod-playerbots/azerothcore-wotlk) from
mid-December 2026 or newer: older ones, such as one from early November 2026, don't compile with this module.

1. Clone this repo into your AzerothCore `modules` folder, as `mod-playerbot-epgp`.
2. Build the server. The database tables are created when it starts.
3. Copy `mod_playerbot_epgp.conf.dist` to `mod_playerbot_epgp.conf` if you want to change anything.
4. Copy `addon/PlayerbotEPGP` to `Interface/AddOns` in your game folder.

## Officers

The guild master and every rank that may edit officer notes can right-click a member in Raid Standings to
award or remove EP and GP, undo the last change or start a member over, and an item in the Loot Log to move
its points to someone else, change or refund its cost, or charge it as off-spec.

## The addon

`/epgp test` shows an example of the bid list and the approval window. Drag either to move it, and
`/epgp reset` puts them back. With more than four items at once, those that don't need you shrink to one line:
click one to open it. With [Journal: Gear Guide](https://github.com/EvilTactician/JournalGearGuide) 3.2.1 or newer, an item
that's an upgrade for you has a green arrow in the list. The loot window closes by itself once all that's left in it is being rolled for. Open the
corpse again if you need it: then it stays open.

## Best in slot lists

They come from [Journal: Gear Guide](https://github.com/EvilTactician/JournalGearGuide), which you don't need
to have installed. There is one per talent tree, and two where a tree has two builds, told apart by the same talent
as in the Gear Guide: Cat and Bear, damage and tank Blood, Fury with and without Titan's Grip, Enhancement with and
without Dual Wield. After a change there, `python3 tools/export_bis.py <JournalGearGuide folder>` writes them
to `data/sql/db-world/mod_playerbot_epgp_bis.sql` again. That needs a server restart, not a build.

## Uninstalling

Remove the module folder and rebuild, then run the two files in `data/sql/uninstall` on the characters and
world databases.

## Credits

- **EvilTactician**: author
- The original EPGP addon, for the GP formula

## License

[MIT](LICENSE)
