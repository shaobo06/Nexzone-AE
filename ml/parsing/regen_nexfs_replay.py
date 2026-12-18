"""Regenerate NexFS replay traces from nexzns-parsed strace .npy files.

The input directory holds files written by ``parse_strace_replay`` in
``strace.py`` -- one ``strace.<pid>.parsed.npy`` per process plus a
``mapping.json``. Each row is a 7-element vector encoded with the strace
``key_ops`` index from ``syscall_filter.json``::

    [time, op_id, hashed_filename, len_or_flags, offset, pid, flags]

NexFS reads its replay traces with ``op_type`` indices that differ from
strace's order: ``main.cpp`` only handles ``0=read, 1=pread64, 2=write,
3=pwrite64, 4=openat, 11=unlink``. To carry per-syscall flag bitfields all
the way to NexFS we widen the format to 7 NexFS columns and introduce a new
``op_type=5`` for fadvise (the strace ``close`` row at op_id=5 is dropped on
the way out, so the slot is free)::

    [time, op_type, hashed_filename, iosize, offset, open_flags, fadvise_advice]

This script is intentionally a pure transform: it does not re-parse any
strace output. Run it once per workload to produce the (N, 7) NexFS trace
files that the updated ``main.cpp`` replay loop consumes.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import sys
from pathlib import Path

import numpy as np


# Strace ``key_ops`` indices defined by ``syscall_filter.json``.
STRACE_OP_READ = 0
STRACE_OP_PREAD64 = 1
STRACE_OP_WRITE = 2
STRACE_OP_PWRITE64 = 3
STRACE_OP_OPENAT = 4
STRACE_OP_CLOSE = 5
STRACE_OP_FSTAT = 6
STRACE_OP_FSYNC = 7
STRACE_OP_LSEEK = 8
STRACE_OP_FADVISE64 = 9
STRACE_OP_FALLOCATE = 10
STRACE_OP_UNLINK = 11
STRACE_OP_READAHEAD = 12

# NexFS replay op-type encoding (see nexfs/main.cpp ``background_trace_thread``).
NEXFS_OP_READ = 0
NEXFS_OP_PREAD64 = 1
NEXFS_OP_WRITE = 2
NEXFS_OP_PWRITE64 = 3
NEXFS_OP_OPENAT = 4
NEXFS_OP_FADVISE = 5  # newly minted slot
NEXFS_OP_UNLINK = 11

# Strace -> NexFS op-type map. Anything not present is dropped.
OP_REMAP = {
    STRACE_OP_READ: NEXFS_OP_READ,
    STRACE_OP_PREAD64: NEXFS_OP_PREAD64,
    STRACE_OP_WRITE: NEXFS_OP_WRITE,
    STRACE_OP_PWRITE64: NEXFS_OP_PWRITE64,
    STRACE_OP_OPENAT: NEXFS_OP_OPENAT,
    STRACE_OP_FADVISE64: NEXFS_OP_FADVISE,
    STRACE_OP_UNLINK: NEXFS_OP_UNLINK,
}

NEXFS_NUM_COLS = 7


def convert_one_file(arr: np.ndarray) -> np.ndarray:
    """Translate a single per-pid strace array into the NexFS replay format."""
    if arr.size == 0:
        return np.zeros((0, NEXFS_NUM_COLS), dtype=np.float64)
    if arr.ndim != 2 or arr.shape[1] < 5:
        raise ValueError(f"Unexpected strace array shape {arr.shape}")

    out_rows = []
    for row in arr:
        op_id = int(row[1])
        if op_id not in OP_REMAP:
            continue  # close/fstat/fsync/lseek/fallocate/readahead are dropped

        new_op = OP_REMAP[op_id]
        time_us = float(row[0])
        hashed = float(row[2])

        if op_id == STRACE_OP_OPENAT:
            # openat: strace col 3 holds the OR'ed open flag bitfield.
            open_flags = float(row[3])
            new_row = [time_us, new_op, hashed, 0.0, 0.0, open_flags, 0.0]
        elif op_id == STRACE_OP_FADVISE64:
            # fadvise64: strace col 3 holds the OR'ed advice bitfield.
            fadvise_advice = float(row[3])
            new_row = [time_us, new_op, hashed, 0.0, 0.0, 0.0, fadvise_advice]
        elif op_id == STRACE_OP_UNLINK:
            new_row = [time_us, new_op, hashed, 0.0, 0.0, 0.0, 0.0]
        else:
            iosize = float(row[3])
            offset = float(row[4])
            new_row = [time_us, new_op, hashed, iosize, offset, 0.0, 0.0]
        out_rows.append(new_row)

    if not out_rows:
        return np.zeros((0, NEXFS_NUM_COLS), dtype=np.float64)
    return np.asarray(out_rows, dtype=np.float64)


def regenerate_directory(src: Path, dst: Path) -> None:
    """Convert every ``*.npy`` (excluding mapping.json) under ``src`` into ``dst``."""
    dst.mkdir(parents=True, exist_ok=True)
    converted = 0
    for entry in sorted(src.iterdir()):
        if entry.name == "mapping.json":
            shutil.copy2(entry, dst / entry.name)
            continue
        if entry.suffix != ".npy":
            continue
        arr = np.load(entry, allow_pickle=False)
        new_arr = convert_one_file(arr)
        np.save(dst / entry.name, new_arr)
        converted += 1
        print(f"  {entry.name}: {arr.shape} -> {new_arr.shape}")
    print(f"Converted {converted} replay files in {src} -> {dst}")


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Convert nexzns parsed strace .npy files into the (N,7) NexFS replay format.",
    )
    parser.add_argument("--input", required=True, type=Path,
                        help="Directory of nexzns parsed strace files (one workload).")
    parser.add_argument("--output", required=True, type=Path,
                        help="Output directory for NexFS-format replay traces.")
    args = parser.parse_args()

    if not args.input.is_dir():
        print(f"Input directory not found: {args.input}", file=sys.stderr)
        return 2
    regenerate_directory(args.input, args.output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
