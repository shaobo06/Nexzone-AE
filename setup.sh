#!/usr/bin/env bash
# Check a Linux host and build the reference NexFS binary.
set -euo pipefail
usage() { echo "Usage: ./setup.sh [--install | --check]"; }
fail() { echo "$*" >&2; exit 1; }
action=setup
case ${1:-} in
  --check|--install) action=${1#--}; shift ;;
  -h|--help) usage; exit ;;
  -*) usage >&2; exit 2 ;;
esac
(( $# == 0 )) || fail "Unexpected arguments. Run ./setup.sh --help."
cd "$(dirname "$0")"
[[ $(uname -sm) == "Linux x86_64" ]] || fail "Use x86-64 Linux."
export PYTHONDONTWRITEBYTECODE=1 MPLBACKEND=Agg
if [[ -x .venv/bin/python3 ]]; then export PATH="$PWD/.venv/bin:$PATH"; fi

host_deps() {
  local tool lib
  for tool in g++ make python3 curl unzip gzip tar sha256sum; do
    command -v "$tool" >/dev/null || { echo "Missing $tool" >&2; return 1; }
  done
  for lib in system filesystem serialization; do
    [[ -f $(g++ -print-file-name="libboost_$lib.so") ]] ||
      { echo "Missing Boost $lib" >&2; return 1; }
  done
}
python_deps() {
  python3 -Bc 'import sys; assert sys.version_info >= (3, 8); import numpy, pandas, matplotlib; from fitz import open, Rect' 2>/dev/null
}
if [[ $action == install ]] && { ! host_deps || ! python_deps; }; then
  command -v apt-get >/dev/null || fail "Install the dependencies in README.md, then run ./setup.sh."
  admin=()
  if (( EUID != 0 )); then admin=(sudo); fi
  "${admin[@]}" apt-get update
  "${admin[@]}" apt-get install -y build-essential libboost-{system,filesystem,serialization}-dev \
    python3 python3-venv curl ca-certificates unzip gzip tar
  if ! python_deps; then
    python3 -m venv .venv
    export PATH="$PWD/.venv/bin:$PATH"
    python3 -m pip install 'numpy>=1.24' 'pandas>=2' 'matplotlib>=3.7' 'PyMuPDF>=1.24'
  fi
fi
host_deps && python_deps || fail "Missing dependencies. On Ubuntu run ./setup.sh --install."
python3 - <<'PY'
import os, shutil
from pathlib import Path
from tempfile import TemporaryDirectory

gib = 1 << 30
ram = os.sysconf("SC_PHYS_PAGES") * os.sysconf("SC_PAGE_SIZE") / gib
scratch = shutil.disk_usage("/dev/shm").free / gib
disk = shutil.disk_usage(".").free / gib
print(f"Host has {len(os.sched_getaffinity(0))} CPUs, {ram:.0f} GiB RAM, "
      f"{scratch:.0f} GiB free in /dev/shm and {disk:.0f} GiB free on disk.")
with TemporaryDirectory(dir="/dev/shm") as tmp:
    probe = Path(tmp) / "test"
    probe.touch(mode=0o700)
    if not os.access(probe, os.X_OK):
        raise SystemExit("NexFS needs execute permission in /dev/shm.")
if scratch < 20 or ram < 90:
    print("Warning: large replays may exhaust memory.")
PY
if [[ $action == check ]]; then
  [[ -x nexfs/main ]] || fail "Run ./setup.sh to build NexFS."
else
  make -C nexfs
fi
echo "NexFS is ready. Run ./download_data.sh to prepare the workloads."
