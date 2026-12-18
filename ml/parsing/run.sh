#!/usr/bin/env bash
# Parse raw blktrace/ and strace/ directories for offline training and replay.
set -euo pipefail
if [[ $# != 1 || ! -d $1/blktrace || ! -d $1/strace ]]; then
  echo "Usage: $0 <directory containing blktrace/ and strace/>" >&2
  exit 2
fi
root=$(realpath "$1")
cd "$(dirname "$0")"

for workload in ycsb-a ycsb-b ycsb-d tpch tpcb; do
  data="../data/$workload/"
  replay="../replay_data/$workload/"
  mkdir -p "$data" "$replay"
  python3 parse.py --stage=blk  --input="$root/blktrace/$workload/" --output="$data"
  python3 parse.py --stage=file --input="$root/strace/$workload/"   --output="$data"
  python3 parse.py --stage=ml   --input="$data"                    --output="$data"
  python3 parse.py --stage=fs   --input="$root/strace/$workload/"   --output="$replay"
done
