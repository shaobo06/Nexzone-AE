#!/usr/bin/env bash
# Download the NexZNS artifact data (one zip on Google Drive) and unpack it in place:
#   traces/<workload>/     replay traces           (~21 GB unpacked)
#   ml/data/               training data + models  (~1.7 GB)
#   ml/predictions/        per-file predictions    (~13 MB)
#
# Run ./download_data.sh to install or reuse the workloads.
# Use --check to validate installed files or --refresh to fetch them again.
set -euo pipefail

ART=$(cd "$(dirname "$0")" && pwd)
DRIVE_ID=1hQkubvvb2uz58Rir7mCGXjBu2R0Pw4sx            # Google Drive file id of nexzns-data.zip
ZIP_SHA256=01a9edb8a744120ab29e8067dfbcc56ec8319f025c3c8ae69eeb7cc4fb6eb821
DL="$ART/.download"
if [[ -x $ART/.venv/bin/python3 ]]; then export PATH="$ART/.venv/bin:$PATH"; fi

check_workloads() (
  cd "$ART" || return 1
  sha256sum --check - <<'SUM' || return 1
008f7395ecc7f942d5c503ab92763e63691210665a3accc2bbb6fa536683f6f7  traces/tpcc-modified/strace.out.6325.parsed.npy
SUM
  python3 - <<'PY'
from pathlib import Path
import numpy as np

for wl, count in (("ycsb-a", 21), ("ycsb-b", 29), ("ycsb-d", 29), ("tpcc", 30), ("auctionmark", 44)):
    suffix = "-fs-modified" if wl.startswith("ycsb") else "-modified"
    files = list((Path("traces") / (wl + suffix)).glob("*.npy"))
    if len(files) != count:
        raise SystemExit(f"{wl} needs {count} v2 trace files. Run ./download_data.sh --refresh.")
    for path in files:
        np.load(path, mmap_mode="r", allow_pickle=False)
    for name in ("ground_truth.npy", "dnn_prediction.npy"):
        path = Path("ml/predictions") / wl / name
        data = np.load(path, allow_pickle=False)
        if not len(data) or data.shape[1:] != (5,) or not np.isfinite(data).all():
            raise SystemExit(f"Invalid predictions in {path}")
print("Checked all five workloads and their prediction files.")
PY
)

if (( $# > 1 )); then echo "Run ./download_data.sh --help for usage." >&2; exit 2; fi
case ${1:-} in
  --check) check_workloads; exit ;;
  --refresh) shift ;;
  -h|--help) echo "Usage: ./download_data.sh [--check | --refresh]"; exit ;;
  -*) echo "Unknown option $1" >&2; exit 2 ;;
  "")
    if [[ -d $ART/traces && -d $ART/ml/predictions && -d $ART/ml/data/runtime ]]; then
      if check_workloads; then echo "Reusing the installed workloads."; exit 0; fi
      echo "Installed data failed validation. Run ./download_data.sh --refresh to replace it." >&2
      exit 1
    fi ;;
esac
if [[ ! -d $ART/traces ]] && (( $(df -Pk "$ART" | awk 'END {print $4}') < 30*1024*1024 )); then
  echo "Allow 30 GiB of free disk space to install the workloads." >&2
  exit 1
fi
mkdir -p "$DL"

if [ $# -ge 1 ]; then
  ZIP=$1
else
  ZIP="$DL/nexzns-data.zip"
  if [ ! -f "$ZIP" ] || [ "$(sha256sum "$ZIP" | cut -d' ' -f1)" != "$ZIP_SHA256" ]; then
    echo "[get ] nexzns-data.zip (5.2 GB)"
    # drive.usercontent.google.com serves large public files without the virus-scan page
    curl -fL --retry 5 --retry-delay 5 -C - -o "$ZIP" \
      "https://drive.usercontent.google.com/download?id=$DRIVE_ID&export=download&confirm=t"
  fi
fi

echo "[check] nexzns-data.zip"
[ "$(sha256sum "$ZIP" | cut -d' ' -f1)" = "$ZIP_SHA256" ] || { echo "checksum mismatch: $ZIP" >&2; exit 1; }

echo "[unzip]"
unzip -o -q "$ZIP" -d "$DL"
( cd "$DL" && sha256sum -c --quiet SHA256SUMS )

for t in predictions ml-data traces-ycsb-a traces-ycsb-b traces-ycsb-d traces-tpcc traces-auctionmark; do
  echo "[untar] $t"
  tar -xzf "$DL/$t.tar.gz" -C "$ART"
  rm -f "$DL/$t.tar.gz"
done
rm -rf "$DL"
check_workloads
echo "done: traces/, ml/data/, ml/predictions/ are in place."
