#!/usr/bin/env python3
"""Writes data/sql/db-world/mod_playerbot_epgp_bis.sql from Journal: Gear Guide's best in slot lists.

    python3 tools/export_bis.py <path to a JournalGearGuide checkout>

Run it after the Gear Guide changes a final list. It uses the addon's own engine, through its simulator in
tools/tests/sim.lua, so the module and the addon always agree. Needs Lua 5.1 (or texlua) on the path.
"""

import pathlib
import re
import shutil
import subprocess
import sys

CLASSES = {"WARRIOR": 1, "PALADIN": 2, "HUNTER": 3, "ROGUE": 4, "PRIEST": 5, "DEATHKNIGHT": 6, "SHAMAN": 7,
           "MAGE": 8, "WARLOCK": 9, "DRUID": 11}
# The last list of each expansion: the simulator's level and progression stage for it.
FINAL = {"L60:S6": 0, "L70:S12": 1, "L80:S17": 2}
# The talent trees (from 0) each list is for: all expansions, or per expansion where they differ.
TREES = {
    "WARRIOR_ARMS": [0], "WARRIOR_FURY": [1], "WARRIOR_FURY_TG": [1], "WARRIOR_PROT": [2],
    "PALADIN_HOLY": [0], "PALADIN_PROT": [1], "PALADIN_RET": [2],
    "HUNTER_BM": [0], "HUNTER_MM": [1], "HUNTER_SV": [2],
    "ROGUE_DAGGERS": [0, 2], "ROGUE_SWORDS": [1],
    "PRIEST_HEAL": {0: [0, 1], 1: [0, 1], 2: [1]}, "PRIEST_DISC": [0], "PRIEST_SHADOW": [2],
    "SHAMAN_ELE": [0], "SHAMAN_ENH": [1], "SHAMAN_ENH_DW": [1], "SHAMAN_RESTO": [2],
    "MAGE_ARCANE": [0], "MAGE_FIRE": [1], "MAGE_FROST": [2],
    "WARLOCK_SHADOW": {0: [0, 1], 1: [0, 1], 2: [0]}, "WARLOCK_DEMO": [1], "WARLOCK_FIRE": [2],
    "DRUID_BALANCE": [0], "DRUID_CAT": [1], "DRUID_BEAR": [1], "DRUID_RESTO": [2],
    "DEATHKNIGHT_BLOOD": [0], "DEATHKNIGHT_TANK": [0], "DEATHKNIGHT_FROST": [1], "DEATHKNIGHT_UNHOLY": [2],
}
# Two builds of one tree: the second is told by a talent the first doesn't take (G.ROLE_TALENT in the addon's
# Engine.lua, BUILD_TALENTS in PlayerbotEPGPPrices.cpp).
SECOND_BUILD = {"DRUID_BEAR", "WARRIOR_FURY_TG", "SHAMAN_ENH_DW", "DEATHKNIGHT_TANK"}
ROW = re.compile(r'^(\w+):\w+:(\w+):(L\d+:S\d+):R0 \w+ step\d+ (\d+) "(.*?)" .*role="bis"')


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    guide = pathlib.Path(sys.argv[1]).resolve()
    lua = next((shutil.which(n) for n in ("lua5.1", "texlua", "lua") if shutil.which(n)), None)
    if not lua:
        sys.exit("Lua 5.1 not found")
    lines = subprocess.run([lua, "tools/tests/sim.lua", "JournalGearGuide"], cwd=guide, check=True,
                           capture_output=True, text=True, encoding="utf-8").stdout.splitlines()

    rows, seen = set(), set()
    for line in lines:
        m = ROW.match(line)
        if not m or m[3] not in FINAL:
            continue
        cls, profile, expansion, item = m[1], m[2], FINAL[m[3]], int(m[4])
        if profile not in TREES:
            sys.exit(f"{profile} is new in the Gear Guide: add its talent trees to TREES")
        trees = TREES[profile]
        seen.add(profile)
        for tree in trees[expansion] if isinstance(trees, dict) else trees:
            rows.add((CLASSES[cls], tree, int(profile in SECOND_BUILD), expansion, item))
    missing = set(TREES) - seen
    if missing:
        sys.exit(f"no final list for {', '.join(sorted(missing))}")

    out = pathlib.Path(__file__).resolve().parent.parent / "data/sql/db-world/mod_playerbot_epgp_bis.sql"
    groups = {}
    for cls, tree, build, expansion, item in sorted(rows):
        groups.setdefault((cls, tree, build, expansion), []).append(item)
    text = """-- mod-playerbot-epgp: best in slot at the end of each expansion, per class and talent tree (from 0).
-- build is 1 for the second build of a tree that has two: Bear, Titan's Grip, Dual Wield and Blood tanks.
-- Exported from Journal: Gear Guide by tools/export_bis.py: don't edit by hand.
DROP TABLE IF EXISTS `mod_playerbot_epgp_bis`;
CREATE TABLE `mod_playerbot_epgp_bis` (
    `class` TINYINT UNSIGNED NOT NULL,
    `tree` TINYINT UNSIGNED NOT NULL,
    `build` TINYINT UNSIGNED NOT NULL,
    `expansion` TINYINT UNSIGNED NOT NULL,
    `item` INT UNSIGNED NOT NULL,
    PRIMARY KEY (`class`, `tree`, `build`, `expansion`, `item`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

INSERT INTO `mod_playerbot_epgp_bis` (`class`, `tree`, `build`, `expansion`, `item`) VALUES
"""
    text += ",\n".join(", ".join(f"({c}, {t}, {b}, {e}, {i})" for i in items) for (c, t, b, e), items in sorted(groups.items()))
    out.write_text(text + ";\n", encoding="utf-8", newline="\n")
    print(f"{out.name}: {len(rows)} entries, {len(groups)} lists")


if __name__ == "__main__":
    main()
