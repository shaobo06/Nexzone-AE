#!/bin/bash
# Run one baseline on one workload and write metrics.json.
#
#   scripts/run_one.sh <baseline> <workload> [out_dir] [stop_s]
#
#   baseline : zns | znsplus | ghostcache | ezns | nexzns | nexzns_mp | nexzns_gt
#   workload : ycsb-a | ycsb-b | ycsb-d | tpcc | auctionmark
#
# Paths default to the artifact layout; override with TRACES=, PREDICTIONS=.
# Run one job per machine (jobs on the same machine interfere).
set -euo pipefail
BL=$1; WL=$2
ART=$(cd "$(dirname "$0")/../.." && pwd)
NEXFS=$ART/nexfs
TRACES=${TRACES:-$ART/traces}
PREDICTIONS=${PREDICTIONS:-$ART/ml/predictions}
OUT=$(realpath -m "${3:-$ART/results/raw/${BL}_${WL}}")
STOP=${4:-400}

case "$WL" in
  ycsb-a|ycsb-b|ycsb-d) TRACE=$WL-fs-modified;;
  tpcc|auctionmark)     TRACE=$WL-modified;;
  *) echo "unknown workload $WL"; exit 1;;
esac
EXTRA=""; PRED=ground_truth.npy
case "$BL" in
  zns)        NAME=large_zone;;
  znsplus)    NAME=znsplus;;
  ghostcache) NAME=biza;;
  ezns)       NAME=ezns;;
  nexzns)     NAME=prediction; PRED=dnn_prediction.npy;;
  nexzns_mp)  NAME=prediction; PRED=dnn_prediction.npy
              EXTRA=',"mispredict_enable":true,"mispredict_threshold":0.30,"mispredict_interval":2';;
  nexzns_gt)  NAME=prediction; PRED=ground_truth.npy;;
  *) echo "unknown baseline $BL"; exit 1;;
esac

RUN=$(mktemp -d /dev/shm/nexfs_XXXX)
mkdir -p "$OUT" "$RUN/dies" "$RUN/out"
cp "$NEXFS/main" "$RUN/main"; ln -s "$NEXFS/include" "$RUN/include"
cat > "$RUN/cfg.json" <<J
{"OUTPUT_CMD_TTY":"/dev/null","data_cache_size":4294967296,"periodic_sync_interval":5,
 "num_bg_iosubmit_threads":3,"num_posix_iosubmit_threads":3,"num_bg_iocomplete_threads":3,
 "EMULATE_FILE_PREFIX":"./dies/file_die","USR_DIR":"./include/zone/","BAD_BLOCK_FILE":"bins/badblock_new.bin",
 "EMULATE_SDF_ACCESS":2,"trace_cache_file_name":"./cache.tmp","gc_high_waterm":0.08,"gc_low_waterm":0.06,
 "workload_cut":2000000,"parse_only":0,"baseline_name":"$NAME","workload_name":"$WL",
 "trace_dir":"$TRACES/$TRACE/","ground_truth_dir":"$PREDICTIONS/$WL/$PRED","stop_time":$STOP$EXTRA}
J
cp "$RUN/cfg.json" "$OUT/"
( cd "$RUN" && ./main cfg.json "$RUN/out/" > "$OUT/run.log" 2>&1 )
python3 "$NEXFS/scripts/parse_metrics.py" "$RUN/out" "$OUT/metrics.json"
cp "$RUN"/out/gc_log_info* "$RUN"/out/file_io_stats* "$OUT/" 2>/dev/null || true
for f in "$RUN"/out/dumpreq.dat.*; do [ -f "$f" ] && gzip -1 -c "$f" > "$OUT/$(basename "$f").gz"; done
rm -rf "$RUN"
echo "done: $OUT/metrics.json"
