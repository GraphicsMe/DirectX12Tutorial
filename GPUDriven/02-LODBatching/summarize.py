"""Summarize GPUDriven02 --benchmark CSV. Python 3, no third-party modules."""
import csv
import math
import statistics
import sys
from collections import defaultdict


def summarize(paths):
    groups = defaultdict(list)
    for run, path in enumerate(paths):
        with open(path, "rb") as raw:
            encoding = "utf-16" if raw.read(2) in (b"\xff\xfe", b"\xfe\xff") else "utf-8-sig"
        with open(path, encoding=encoding, newline="") as src:
            rows = csv.DictReader(line for line in src if not line.startswith("***Adapter:"))
            for row in rows:
                row["round"] = int(row["round"]) + 6 * run
                if (int(row["candidates"]), int(row["distance"])) not in {(16384, 85), (1000000, 256)}:
                    raise ValueError("Unexpected candidate count / view distance")
                groups[int(row["candidates"]), row["path"]].append(row)
    expected = {(n, name) for n in (16384, 1000000)
                for name in ("lod0", "fixed", "compact")}
    if set(groups) != expected:
        raise ValueError("Missing benchmark case")
    out = csv.writer(sys.stdout, lineterminator="\n")
    rounds = range(1, 6 * len(paths) + 1)
    expected_keys = {(i, j) for i in rounds for j in range(1, 241)}
    out.writerow(["candidates", "path", "frames", "fps", "frame_ms", "p95_ms",
                  "cpu_prep_ms", "gpu_prep_ms", "gpu_tree_ms", "gpu_scene_ms",
                  *(f"round{i}_fps" for i in rounds)])
    for (count, name), group in sorted(groups.items()):
        keys = {(int(r["round"]), int(r["sample"])) for r in group}
        if len(group) != len(expected_keys) or keys != expected_keys:
            raise ValueError(f"Incomplete samples for {count} {name}")
        intervals = sorted(float(r["frame_ms"]) for r in group)
        avg = statistics.mean(intervals)
        p95 = intervals[math.ceil(len(intervals) * .95) - 1]
        means = [statistics.mean(float(r[field]) for r in group) for field in
                 ("cpu_prep_ms", "gpu_prep_ms", "gpu_tree_ms", "gpu_scene_ms")]
        fps = [1000 / statistics.mean(float(r["frame_ms"]) for r in group
               if r["round"] == i) for i in rounds]
        out.writerow([count, name, len(group), round(1000 / avg, 1), round(avg, 4),
                      round(p95, 4), *(round(x, 4) for x in means), *(round(x, 1) for x in fps)])


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("Usage: python summarize.py samples.csv [another.csv ...]")
    summarize(sys.argv[1:])
