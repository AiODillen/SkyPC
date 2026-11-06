#!/usr/bin/env python3
"""Turn EOS_SCREEN_SURVEY CSVs into a Markdown checklist grouped by stable scene key."""
import argparse
import csv
from collections import defaultdict
from pathlib import Path


def markdown(paths):
    scenes = defaultdict(list)
    for path in paths:
        with Path(path).open(newline="") as stream:
            reader = csv.DictReader(stream)
            required = {"first_frame", "last_frame", "scene_key", "top", "bottom", "single_screen", "shot"}
            if not required.issubset(reader.fieldnames or []):
                raise ValueError(f"{path}: missing screen survey columns")
            for row in reader:
                # Reject truncated/live output instead of silently emitting an incomplete review.
                if any(row.get(key) is None for key in required):
                    raise ValueError(f"{path}: incomplete CSV row")
                first, last = int(row["first_frame"]), int(row["last_frame"])
                if first < 1 or last < first:
                    raise ValueError(f"{path}: invalid frame range {first}..{last}")
                scenes[row["scene_key"]].append((Path(path).name, first, last, row))
    lines = ["# Two-screen scene survey", "", "Top is the left image; bottom is the right. Frame ranges are inclusive.", ""]
    for key, runs in scenes.items():
        lines += [f"## `{key}`", ""]
        for source, first, last, row in runs:
            lines += [f"- [ ] {source}, frames {first}–{last} ({last-first+1}); single-screen shows **{row['single_screen']}**.",
                      f"  Top: {row['top']}", f"  Bottom: {row['bottom']}"]
            if row["shot"]:
                lines += [f"  Shot: [both screens](<{row['shot']}>)."]
        lines.append("")
    if not scenes:
        lines += ["No two-screen content runs.", ""]
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", nargs="+", type=Path)
    parser.add_argument("-o", "--output", type=Path)
    args = parser.parse_args()
    result = markdown(args.csv)
    if args.output:
        args.output.write_text(result)
    else:
        print(result, end="")


if __name__ == "__main__":
    main()
