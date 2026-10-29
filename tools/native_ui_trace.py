#!/usr/bin/env python3
"""Summarize EOS_UI_TRACE without printing extracted game text. Trace files stay local."""
import argparse
from collections import Counter
import json


def summarize(path):
    events, classes, producers, draws, queue = Counter(), Counter(), Counter(), Counter(), Counter()
    timings, drops, frames = [], 0, 0
    with open(path) as stream:
        for line in stream:
            if not line.endswith("\n"):
                break  # a live trace may end in a buffered partial record
            fields = line.split()
            if not fields or fields[0] == "#":
                continue
            if fields[0] == "E":
                name = fields[2]
                events[name] += 1
                producers[name + ":" + fields[7]] += 1
                if name == "Render3dElement64":
                    offset = int(fields[3], 16) - 0x022A921C
                    if 0 <= offset < 20 * 0xE0:
                        draws[f"slot={offset // 0xE0},offset=0x{offset % 0xE0:x}"] += 1
                    offset = int(fields[3], 16) - 0x022A881C
                    if 0 <= offset < 20 * 0x80:
                        queue[f"queue_index={offset // 0x80},offset=0x{offset % 0x80:x}"] += 1
            elif fields[0] == "W":
                classes[fields[4] + ":" + fields[6]] += 1
            elif fields[0] == "F":
                frames += 1
                drops += int(fields[3].split("=")[1])
                timings.append(int(fields[4].split("=")[1]))
    timings.sort()
    def percentile(q):
        return timings[min(len(timings)-1, int((len(timings)-1)*q))] if timings else None
    return dict(frames=frames, dropped_events=drops, events=dict(events),
                window_transitions_by_update_screen=dict(classes), producers=dict(producers),
                window_draw_addresses=dict(draws), queued_window_draw_addresses=dict(queue),
                extract_write_us=dict(p50=percentile(.5), p95=percentile(.95), p99=percentile(.99), maximum=max(timings, default=0)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace")
    args = parser.parse_args()
    print(json.dumps(summarize(args.trace), indent=2))


if __name__ == "__main__":
    main()
