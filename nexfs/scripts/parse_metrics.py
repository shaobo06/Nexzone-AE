#!/usr/bin/env python3
"""Compute bandwidth, tail latency and GC metrics from one NexFS run.

usage: parse_metrics.py <run_out_dir> <metrics.json>

dumpreq columns (0-based): 0 rw (0 read, 1 write), 1 pages (16 KB),
8 issue time (us), 9 completion time (us), 16 is_gc_write, 17 channel (-1 = page-cache hit).
"""
import sys, os, glob, json
import numpy as np, pandas as pd

out, dst = sys.argv[1], sys.argv[2]
PAGE = 16384
dr = glob.glob(os.path.join(out, "dumpreq.dat.*"))[0]
df = pd.read_csv(dr, sep=r"\s+", header=None, usecols=[0, 1, 8, 9, 16, 17],
                 names=["rw", "pg", "t_issue", "t_done", "gc", "chl"], engine="c")
fg = df[df.gc == 0]                                   # application (foreground) requests
lat = (fg.t_done - fg.t_issue).values
lat = lat[lat >= 0]
dur = (df.t_done.max() - df.t_issue.min()) / 1e6
m = dict(duration_s=float(dur),
         device_mbs=float(fg.pg[fg.chl != -1].sum() * PAGE / 2**20 / dur),   # served by flash
         total_mbs=float(fg.pg.sum() * PAGE / 2**20 / dur),                  # incl. page-cache hits
         written_pages=int(fg.pg[fg.rw == 1].sum()))
for name, p in [("p50_us", 50), ("p99_us", 99), ("p999_us", 99.9), ("p9999_us", 99.99)]:
    m[name] = float(np.percentile(lat, p))
gl = glob.glob(os.path.join(out, "gc_log_info*"))
if gl:
    g = pd.read_csv(gl[0], sep=r"\s+")
    m["gc_victim_zones"] = int(len(g))
    m["gc_valid_page_copies"] = int(g.valid_page_count.sum())
    if m["written_pages"]:
        m["gc_copies_per_written_page"] = m["gc_valid_page_copies"] / m["written_pages"]
json.dump(m, open(dst, "w"), indent=1)
print(json.dumps(m, indent=1))
