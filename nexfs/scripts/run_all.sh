#!/bin/bash
# Run every baseline on every workload, sequentially, then print a table.
# One run takes ~5-8 min (400 s replay + setup). For faster turnaround run
# scripts/run_one.sh on several machines in parallel (one job per machine).
D=$(cd "$(dirname "$0")" && pwd)
for wl in ycsb-a ycsb-b ycsb-d tpcc auctionmark; do
  for bl in zns znsplus ghostcache ezns nexzns nexzns_mp; do
    "$D/run_one.sh" $bl $wl
  done
done
python3 "$D/summarize.py" "$D/../../results/raw"
