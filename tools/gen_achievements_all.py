#!/usr/bin/env python3
"""Writes tests/scenarios/achievements_all.txt: every achievement of game/src/achievements.txt unlocked in the running game,
one per step. From the user's town save (Beach Cave and Drenched Bluff cleared, one faint), each step writes one achievement's
condition into game memory (EU addresses; HANDOFF "Achievements") at frame F = 1201 + 60 n, and that achievement alone
unlocks two checks later, at F + 59. Run again after changing the table; ctest `achievements` fails while a key is missing."""
import os, re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
V, LOG, BAG, RANK = 0x022AB9EC, 0x022ABFDC, 0x022A4164, 0x022AC264  # script vars, adventure log, bag (both fixed in this run)
CONQ = V + 0x1F7
LOGOFF = {'dungeons': 0x10, 'evolutions': 0x18, 'eggs': 0x1C, 'faints': 0x24, 'joined': 0x2C, 'battled': 0x30, 'moves': 0x34,
          'recycled': 0x3C, 'onefloor': 0x28, 'bigtreasure': 0x38}
conq = [0] * 32; conq[0] = 0x0E          # the town save: dungeons 1 2 3
feats = [0] * 16; feats[0], feats[1] = 0x3E, 0x02  # its Adventure Log feats (counter lines)
steps = []


def bits(arr, base, ids):
    changed = set()
    for i in ids:
        arr[i // 8] |= 1 << (i % 8); changed.add(i // 8)
    return [(base + b, arr[b]) for b in sorted(changed)]


def le(addr, v, n=4): return [(addr + i, (v >> (8 * i)) & 0xFF) for i in range(n)]
def feat(*ids): return bits(feats, LOG, ids)
def cleared(*ids): return bits(conq, CONQ, ids)
def log(f, v): return le(LOG + LOGOFF[f], v)


def step(pokes, key=None, note="", forbid=None): steps.append((pokes, key, forbid, note))


table = [l.split() for l in open(os.path.join(ROOT, "game/src/achievements.txt"), encoding="utf-8")
         if l.strip() and not l.startswith("#")]
at_load = {"beach_cave", "drenched_bluff", "first_faint"}
# Story, dungeons first (their bits are read directly)
for key, d in [("mt_bristle", 5), ("waterfall_cave", 6), ("apple_woods", 7), ("foggy_forest", 12), ("steam_cave", 16),
               ("amp_plains", 19), ("quicksand", 23), ("crystal_lake", 26), ("sealed_ruin", 31), ("brine_cave", 37),
               ("hidden_land", 39), ("spacial_rift", 66), ("zero_isle_south", 102), ("destiny_tower", 104), ("final_maze", 191)]:
    step(cleared(d), key, f"dungeon {d} cleared")
step(cleared(*range(200, 222)), "cleared_all_40", "22 more dungeons: 40 cleared")
# The game's own Adventure Log feats
for key, ids in [("hot_spring", [13]), ("fogbound_lake", [14]), ("back_to_present", [15]), ("temporal_tower", [16]),
                 ("graduated", [17]), ("sky_peak", [18]), ("aegis_secret", [19]), ("dark_crater", [20]),
                 ("special_episodes", range(21, 26)), ("seven_treasures", range(26, 33)), ("dojo_complete", [33]),
                 ("all_challenges", [34]), ("zero_isle_all", [35]),
                 ("legendary_birds", [36, 37, 38]), ("genetic_pair", [39, 40]), ("legendary_beasts", [42, 43, 44]),
                 ("tower_duo", [45, 46]), ("regi_quartet", [48, 49, 50, 65]), ("eon_duo", [51, 52]),
                 ("weather_trio", [53, 54, 55]), ("lake_trio", [59, 60, 61]), ("treasure_guardians", [64, 66]),
                 ("creation_trio", [62, 63]), ("lunar_duo", [67, 70]), ("sea_guardians", [68, 69]),
                 ("mythical", [47, 56, 57, 71]), ("all_legends", [41, 58])]:
    step(feat(*ids), key, "feats " + ",".join(map(str, ids)))
# Counters
for key, f, v in [("dungeons_10", "dungeons", 10), ("dungeons_50", "dungeons", 50), ("dungeons_150", "dungeons", 150),
                  ("joined_10", "joined", 10), ("joined_50", "joined", 50), ("joined_150", "joined", 150), ("joined_300", "joined", 300),
                  ("battled_200", "battled", 200), ("evolved", "evolutions", 1), ("egg_hatched", "eggs", 1), ("faints_100", "faints", 100),
                  ("recycled_50", "recycled", 50), ("one_floor_50", "onefloor", 50), ("big_treasure", "bigtreasure", 1)]:
    step(log(f, v), key, f"log {f} {v}")
step(bits([0] * 68, LOG + 0x16C, range(480, 488)), "moves_behind", "8 more moves flagged, the counter still 5 (the glitch)")
step(log("moves", 100), "moves_100", "log moves 100")
step(bits([0] * 176, LOG + 0x1B0, range(1024, 1280)), "items_250", "256 more kinds of items")
step(le(BAG + 0x1394, 99999), "deep_pockets", "99,999 Poke carried")
step(le(BAG + 0x13A0, 9999999), "duskull_bank", "9,999,999 Poke in the bank")
step([(V + 0x107, 0x41), (V + 0x108, 0), (V + 0x111, 0x41), (V + 0x112, 0)], "same_names", "hero and partner both named A")
for key, v in [("rank_bronze", 100), ("rank_diamond", 3200), ("rank_master", 13500)]:
    step(le(RANK, v), key, f"{v} rank points")
step(le(RANK, 100000), None, "100000 points without the Guildmaster flag: stays Master", forbid="rank_guildmaster")
step([(V + 0x191, 0x40)], "rank_guildmaster", "PERFORMANCE_PROGRESS_LIST flag 22")

covered = {k for _, k, _, _ in steps if k} | at_load
missing = {row[1] for row in table} - covered
if missing:
    raise SystemExit(f"not covered: {sorted(missing)}")
out = ["# Made by tools/gen_achievements_all.py (run it after changing game/src/achievements.txt). Every achievement in the",
       "# running game (development build: these writes count as cheats, which a development build ignores). The user's town",
       "# save (an older version's) unlocks its three at load; then each step writes one achievement's condition into game",
       "# memory and that achievement, and only it, unlocks two checks later: written at F = 1201 + 60 n, unlocked at F + 59.",
       "save eos-town-user", "repeat 600 1100 45 press A 2"]
out += [f"expect ^achievement: unlocked {k} \\(frame 900\\)$" for k in sorted(at_load)]
out += ["expect ^achievement: casual from now \\(debug", "forbid ^achievement: paused"]
args = []
for n, (pokes, key, forbid, note) in enumerate(steps):
    f = 1201 + 60 * n
    out.append(f"# {n}: {note}")
    args += [f"--poke-at-frame {f} {a:08x} {v}" for a, v in pokes]
    if key: out.append(f"expect ^achievement: unlocked {key} \\(frame {f + 59}\\)$")
    if forbid: out.append(f"forbid ^achievement: unlocked {forbid} \\(frame {f + 59}\\)$")
out += ["arg " + " ".join(args), f"frames {1201 + 60 * len(steps) + 60}",
        f"forbid ^achievement: unlocked .*\\(frame (?!900\\)|{'|'.join(str(1260 + 60 * n) for n in range(len(steps)))}\\))"]
open(os.path.join(ROOT, "tests/scenarios/achievements_all.txt"), "w").write("\n".join(out) + "\n")
print(f"{len(steps)} steps, {len(covered)} achievements")
