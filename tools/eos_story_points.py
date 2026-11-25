#!/usr/bin/env python3
"""Developer-only: derive game/src/story_points.txt (the story jump table) from the decompiled COMMON/unionall.exps.

Usage: tools/eos_story_points.py EXPS_DIR > game/src/story_points.txt   (EXPS_DIR from tools/eos_decompile_scripts.py)
EVENT_DIVIDE_FIRST/SECOND/AFTER choose the routine from SCENARIO_MAIN = scn[chapter, step]; a set SCENARIO_MAIN_BIT_FLAG[3]
means "back from a dungeon" and then $DUNGEON_ENTER chooses. Rows (only identifiers and numbers, no game text):
  start  CHAPTER STEP -  ROUTINE     SCENARIO_MAIN = chapter.step, flag 3 clear: the chapter's own routine runs
  return CHAPTER -    DUNGEON ROUTINE flag 3 set and DUNGEON_ENTER = dungeon (-1 = the default branch)
  scene   CHAPTER -   LEVEL   SCENE   one scene script (SCRIPT/LEVEL/scene.ssb) played by itself (chapter 100 = special episodes S*,
                                      101 = other stories N*, 102 = title and common T*/C*/QUIZ*)
  routine CHAPTER -   -       NAME    any story routine EVENT_Mxx_* (chapter = xx + 1): requested directly, SCENARIO_MAIN = chapter.0
"""
import re
import sys

ROUTINE = re.compile(r"JumpCommon\(CORO_(EVENT_\w+)\)")


def block(lines, i, indent):
    """Lines of the case starting at lines[i] up to the next line at the same indent that starts a case/default."""
    j = i + 1
    while j < len(lines):
        s = lines[j]
        if s.startswith(" " * indent) and not s.startswith(" " * (indent + 1)) and (s.strip().startswith(("case", "default", "}"))):
            break
        j += 1
    return lines[i + 1:j]


def main():
    text = open(sys.argv[1] + "/COMMON/unionall.exps", encoding="utf-8").read().split("\n")
    out = []
    for name in ("EVENT_DIVIDE_FIRST", "EVENT_DIVIDE_SECOND", "EVENT_DIVIDE_AFTER"):
        start = next(i for i, s in enumerate(text) if s.startswith(f"coro {name} "))
        end = next(i for i in range(start + 1, len(text)) if text[i] == "}")
        body = text[start:end]
        for i, s in enumerate(body):
            m = re.match(r"^        case == (\d+):", s)
            if not m:
                continue
            chapter = int(m.group(1))
            lines = block(body, i, 8)
            joined = "\n".join(lines)
            if "$SCENARIO_MAIN_BIT_FLAG[3] ) {" in joined and "} else {" in joined:
                flag, fresh = joined.split("} else {", 1)
            elif "$SCENARIO_MAIN_BIT_FLAG[3] ) {" in joined:
                flag, fresh = joined, ""
            else:
                flag, fresh = "", joined
            # dungeon return branches
            current = None
            seen = set()
            for l in flag.split("\n"):
                c = re.match(r"\s+case (\d+):", l)
                if c:
                    current = int(c.group(1))
                if "default:" in l:
                    current = -1
                r = ROUTINE.search(l)
                if r:
                    key = current if current is not None else -1
                    if key not in seen:
                        seen.add(key)
                        out.append((chapter, 1, f"return {chapter} - {key} {r.group(1)}"))
                    current = None
            # fresh branch: steps of scn[1]
            step = None
            fseen = set()
            for l in fresh.split("\n"):
                c = re.match(r"\s+case (\d+):", l)
                if c:
                    step = int(c.group(1))
                r = ROUTINE.search(l)
                if r and (step if step is not None else 0) not in fseen:
                    k = step if step is not None else 0
                    fseen.add(k)
                    out.append((chapter, 0, f"start {chapter} {k} - {r.group(1)}"))
                    step = None
    for l in text:
        m = re.match(r"^coro (EVENT_M(\d\d)_\w+) \{", l)
        if m:
            chapter = int(m.group(2)) + 1
            out.append((chapter, 2, f"routine {chapter} - - {m.group(1)}"))
    import os
    base = sys.argv[1]
    for level in sorted(os.listdir(base)):
        folder = os.path.join(base, level)
        if level == "COMMON" or not os.path.isdir(folder):
            continue
        for f in sorted(os.listdir(folder)):
            name = f[:-5] if f.endswith(".exps") else None
            if not name:
                continue
            m = re.match(r"^m(\d\d)[a-z]\d{4}$", name)
            if m:
                chapter = int(m.group(1)) + 1
            elif re.match(r"^s\d\d[a-z]\d{4}$", name):
                chapter = 100
            elif re.match(r"^n\d\d[a-z]\d{4}$", name):
                chapter = 101
            elif re.match(r"^([tc]\d\d[a-z]\d{4}|quiz\d\d)$", name):
                chapter = 102
            else:
                continue
            out.append((chapter, 3, f"scene {chapter} - {level} {name.upper()}"))
    out.sort(key=lambda t: (t[0], t[1], t[2].split()[-1] if t[1] == 3 else ""))
    print("# Story jump table (tools/eos_story_points.py): kind chapter step dungeon routine. Identifiers only.")
    for _, _, line in out:
        print(line)


if __name__ == "__main__":
    main()
