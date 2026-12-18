#!/usr/bin/env bash
# Run single-workload evaluations and draw the AE figures.
set -euo pipefail
cd "$(dirname "$0")"
if [[ -x .venv/bin/python3 ]]; then export PATH="$PWD/.venv/bin:$PATH"; fi
export MPLBACKEND=Agg PYTHONDONTWRITEBYTECODE=1
usage() { echo "Usage: ./evaluate.sh [full|plot|bars|quick] [output-directory]"; }
fail() { echo "$*" >&2; exit 1; }
(( $# <= 2 )) || { usage >&2; exit 2; }
mode=${1:-full}
out=${2:-results}
case "$mode" in
  full)
    read -ra systems <<< "${SYSTEMS:-zns znsplus ghostcache ezns nexzns}"
    read -ra workloads <<< "${WORKLOADS:-ycsb-a ycsb-b ycsb-d tpcc auctionmark}"
    seconds=${REPLAY_SECONDS:-400} ;;
  quick) systems=(zns nexzns); workloads=(ycsb-a); seconds=10; out=${2:-results/quick} ;;
  plot|bars) ;;
  -h|--help) usage; exit ;;
  *) usage >&2; exit 2 ;;
esac

if [[ $mode == full || $mode == quick ]]; then
  runner=nexfs/scripts/run_one.sh
  [[ -x nexfs/main ]] || fail "Run ./setup.sh first."
  [[ $seconds =~ ^[1-9][0-9]*$ ]] || fail "REPLAY_SECONDS must be a positive integer."
  [[ " ${systems[*]} " == *" zns "* && " ${systems[*]} " == *" nexzns "* ]] ||
    fail "Include zns and nexzns to compare performance."
  (( ${#workloads[@]} )) || fail "Select at least one workload."
  for system in "${systems[@]}"; do
    case $system in zns|znsplus|ghostcache|ezns|nexzns) ;; *) fail "Unknown system $system" ;; esac
  done
  for wl in "${workloads[@]}"; do
    case $wl in ycsb-a|ycsb-b|ycsb-d) trace=$wl-fs-modified ;;
      tpcc|auctionmark) trace=$wl-modified ;; *) fail "Unknown workload $wl" ;; esac
    [[ -d ${TRACES:-$PWD/traces}/$trace && -f ${PREDICTIONS:-$PWD/ml/predictions}/$wl/dnn_prediction.npy &&
       -f ${PREDICTIONS:-$PWD/ml/predictions}/$wl/ground_truth.npy ]] ||
      fail "Missing $wl inputs. Run ./download_data.sh first."
  done
  access=$(sed -nE 's/.*"EMULATE_SDF_ACCESS"[[:space:]]*:[[:space:]]*([0-9]+),.*/\1/p' "$runner")
  if [[ $access != 2 && ( $access != 0 || ! -c /dev/nexus0 || ! -r /dev/nexus0 || ! -w /dev/nexus0 ) ]]; then
    fail "Hardware replay requires the dedicated Nexus OCSSD host. Use mode 2 for simulation."
  fi
  mkdir -p "$out/raw"
  if compgen -G "$out/raw/*" >/dev/null; then
    fail "Existing runs in $out/raw. Use ./evaluate.sh plot $out or choose another output directory."
  fi
  for wl in "${workloads[@]}"; do
    for system in "${systems[@]}"; do
      echo "Running $system on $wl for up to $seconds seconds"
      "$runner" "$system" "$wl" "$out/raw/${system}_$wl" "$seconds"
    done
  done
fi
options=()
for paper in paper.pdf *-paper[0-9]*.pdf; do
  if [[ -f $paper ]]; then options=(--paper "$paper"); break; fi
done
if [[ $mode != bars ]]; then
  python3 figures/plot_replay.py "$out" "${options[@]}"
fi
if [[ $mode != quick ]]; then
  python3 figures/bars/plot_bars.py --ae --out "$out/figures" "${options[@]}"
fi
