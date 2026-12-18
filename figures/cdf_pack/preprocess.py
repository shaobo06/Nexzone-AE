#!/usr/bin/env python3
"""
Preprocess raw .dat files into small .npz files for fast CDF plotting.
For each baseline/workload, saves downsampled sorted latencies (all/read/write)
to preprocessed/{baseline}_{workload}.npz (~10K points per curve).
"""

import os
import sys
import numpy as np

DATA_DIR = os.path.dirname(os.path.abspath(__file__))
OUT_DIR = os.path.join(DATA_DIR, 'preprocessed')

BASELINES = ['large_zone', 'prediction', 'znsplus', 'ezns', 'biza']
WORKLOADS = ['tpcc', 'auctionmark', 'ycsba', 'ycsbb', 'ycsbd']

N_SAMPLE = 10000  # points per CDF curve


def downsample_sorted(arr, n=N_SAMPLE):
    """Evenly sample n points from a sorted array, always including first and last."""
    if len(arr) <= n:
        return arr
    idx = np.linspace(0, len(arr) - 1, n, dtype=np.int64)
    return arr[idx]


def process_file(path):
    sys.stdout.write('  %s ... ' % os.path.basename(path))
    sys.stdout.flush()

    read_lat = []
    write_lat = []
    skipped = 0

    with open(path, 'rb') as f:
        for line in f:
            line = line.replace(b'\x00', b'').decode('ascii', errors='ignore')
            parts = line.split()
            if len(parts) < 10:
                skipped += 1
                continue
            try:
                lat = int(parts[9]) - int(parts[8])
            except ValueError:
                skipped += 1
                continue
            if parts[0] == '0':
                read_lat.append(lat)
            else:
                write_lat.append(lat)

    read_lat = np.sort(np.array(read_lat, dtype=np.int64))
    write_lat = np.sort(np.array(write_lat, dtype=np.int64))
    all_lat = np.sort(np.concatenate([read_lat, write_lat]))

    result = {
        'all': downsample_sorted(all_lat),
        'read': downsample_sorted(read_lat),
        'write': downsample_sorted(write_lat),
    }

    msg = '%d total (%d read, %d write)' % (len(all_lat), len(read_lat), len(write_lat))
    if skipped:
        msg += ', %d skipped' % skipped
    print(msg)
    return result


if __name__ == '__main__':
    os.makedirs(OUT_DIR, exist_ok=True)

    for wl in WORKLOADS:
        print('[%s]' % wl)
        for bl in BASELINES:
            filename = '%s_%s.dat' % (bl, wl)
            path = os.path.join(DATA_DIR, filename)
            if not os.path.exists(path):
                print('  [skip] %s not found' % filename)
                continue
            data = process_file(path)
            out_path = os.path.join(OUT_DIR, '%s_%s.npz' % (bl, wl))
            np.savez_compressed(out_path, **data)

    print('Done. Preprocessed files in %s/' % OUT_DIR)
