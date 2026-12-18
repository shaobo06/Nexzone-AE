"""Build per-workload training datasets from NexFS runtime CSVs.

The CSVs are produced by the modified ``dump_file_io_statistics`` in
``nexfs/include/file_io_stats.hpp`` and have the column order::

    inode_id, filehash,
    avg_read_iops, avg_write_iops, avg_read_io_size, avg_write_io_size,
    offset_entropy, read_write_ratio, max_concurrent_accesses, avg_open_time,
    avg_readahead_size, max_fallocate_size, fadvise_flags, open_flags,
    fsync_frequency, fstat_frequency,
    lifetime_bandwidth_demand, peak_bandwidth_1s, total_write_bytes, overwrite_ratio,
    total_read_ops, total_write_ops, total_read_bytes, total_active_time_us,
    first_open_time

The training pipeline in ``models.py`` (``generate_ml_input_output_for_target_workload``)
expects, per workload directory ``<out>/<workload>/``::

    training_input_features.npy   shape (N, 14) -- F1..F14
    training_output_features.npy  shape (N, 4)  -- bandwidth (B/s), overwrite_ratio, size (B), isolation

Indices 0 (bandwidth) and 2 (size) are scaled by ``models.py`` after loading
(``/ 1024**2`` for bandwidth -> MB/s and ``/ 1024**3`` for size -> GB), so we
must hand them in raw bytes/byte-rate units.

Usage::

    python3 build_from_nexfs_csv.py \
        --input  /path/to/nexfs/data/runtime_profiling \
        --output /path/to/nexzns/data/runtime \
        --baseline perfect_prediction
"""

from __future__ import annotations

import argparse
import csv
import os
import sys
from pathlib import Path

import numpy as np


# Column order in the NexFS CSV (must match dump_file_io_statistics).
INPUT_COLS = [
    "avg_read_iops",
    "avg_write_iops",
    "avg_read_io_size",
    "avg_write_io_size",
    "offset_entropy",
    "read_write_ratio",
    "max_concurrent_accesses",
    "avg_open_time",
    "avg_readahead_size",
    "max_fallocate_size",
    "fadvise_flags",
    "open_flags",
    "fsync_frequency",
    "fstat_frequency",
]

# Output columns (raw, before models.py applies its /MB and /GB scaling).
OUTPUT_BANDWIDTH_COL = "lifetime_bandwidth_demand"  # CSV unit: MB/s
OUTPUT_OVERWRITE_COL = "overwrite_ratio"
OUTPUT_SIZE_COL = "total_write_bytes"
ISOLATION_PLACEHOLDER = 0.0  # Paper §3.3: isolation predictor not retrained


def safe_float(val: str) -> float:
    if val is None or val == "":
        return 0.0
    try:
        f = float(val)
    except ValueError:
        return 0.0
    if not np.isfinite(f) or f < 0:
        return 0.0
    return f


def csv_to_arrays(csv_path: Path) -> tuple[np.ndarray, np.ndarray]:
    inputs: list[list[float]] = []
    outputs: list[list[float]] = []
    with csv_path.open() as fh:
        reader = csv.DictReader(fh)
        missing = [c for c in INPUT_COLS + [OUTPUT_BANDWIDTH_COL, OUTPUT_OVERWRITE_COL,
                                            OUTPUT_SIZE_COL] if c not in reader.fieldnames]
        if missing:
            raise ValueError(f"{csv_path}: missing required columns {missing}")
        for row in reader:
            input_vec = [safe_float(row[c]) for c in INPUT_COLS]
            # Ignore rows with no I/O whatsoever -- they would corrupt training.
            r_iops = input_vec[0]
            w_iops = input_vec[1]
            if r_iops == 0 and w_iops == 0:
                continue
            mb_per_sec = safe_float(row[OUTPUT_BANDWIDTH_COL])
            bytes_per_sec = mb_per_sec * 1024.0 * 1024.0  # models.py rescales /1024**2 -> MB/s
            overwrite = safe_float(row[OUTPUT_OVERWRITE_COL])
            size_bytes = safe_float(row[OUTPUT_SIZE_COL])
            outputs.append([bytes_per_sec, overwrite, size_bytes, ISOLATION_PLACEHOLDER])
            inputs.append(input_vec)
    if not inputs:
        return (np.zeros((0, len(INPUT_COLS)), dtype=np.float64),
                np.zeros((0, 4), dtype=np.float64))
    return np.asarray(inputs, dtype=np.float64), np.asarray(outputs, dtype=np.float64)


def find_csvs(input_root: Path, baseline: str) -> dict[str, Path]:
    """Map workload-name -> csv path for the chosen baseline."""
    baseline_dir = input_root / baseline
    if not baseline_dir.is_dir():
        raise SystemExit(f"baseline directory not found: {baseline_dir}")
    out: dict[str, Path] = {}
    for entry in sorted(baseline_dir.iterdir()):
        if not entry.is_file() or entry.suffix != ".csv":
            continue
        # filename: file_io_stats.<workload>.<baseline>.csv
        parts = entry.name.split(".")
        if len(parts) != 4 or parts[0] != "file_io_stats":
            continue
        workload = parts[1]
        out[workload] = entry
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", required=True, type=Path,
                        help="Root of NexFS runtime profiling CSVs (data/runtime_profiling).")
    parser.add_argument("--output", required=True, type=Path,
                        help="Output dataset root (e.g. nexzns/data/runtime).")
    parser.add_argument("--baseline", default="perfect_prediction",
                        help="Which baseline's CSVs to use as the canonical training source.")
    args = parser.parse_args()

    csvs = find_csvs(args.input, args.baseline)
    if not csvs:
        print(f"No CSVs found under {args.input}/{args.baseline}", file=sys.stderr)
        return 2

    args.output.mkdir(parents=True, exist_ok=True)
    total_rows = 0
    for workload, csv_path in csvs.items():
        inputs, outputs = csv_to_arrays(csv_path)
        wl_dir = args.output / workload
        wl_dir.mkdir(parents=True, exist_ok=True)
        np.save(wl_dir / "training_input_features.npy", inputs)
        np.save(wl_dir / "training_output_features.npy", outputs)
        print(f"  {workload}: {len(inputs)} rows -> {wl_dir}")
        total_rows += len(inputs)

    print(f"Wrote {total_rows} total rows for {len(csvs)} workloads to {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
