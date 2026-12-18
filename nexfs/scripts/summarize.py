#!/usr/bin/env python3
"""Print one row per run from results/raw/<baseline>_<workload>/metrics.json."""
from pathlib import Path
import sys, os, glob, json
WORKLOADS = ["ycsb-a", "ycsb-b", "ycsb-d", "tpcc", "auctionmark"]
root = sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parents[2] / "results/raw"
print(f"{'workload':12s} {'baseline':11s} {'dev MB/s':>9s} {'P99 us':>8s} {'P99.9 us':>9s} {'GC copies/written page':>23s}")
for f in sorted(glob.glob(os.path.join(root, "*", "metrics.json"))):
    name = os.path.basename(os.path.dirname(f))
    wl = next((w for w in WORKLOADS if name.endswith("_" + w)), None)
    if wl is None:
        continue
    bl = name[: -len(wl) - 1]
    m = json.load(open(f))
    print(f"{wl:12s} {bl:11s} {m['device_mbs']:9.1f} {m['p99_us']:8.0f} {m['p999_us']:9.0f} {m.get('gc_copies_per_written_page', float('nan')):23.3f}")
