#!/usr/bin/env python3
"""
Preprocess collocation latency data from lc_latencies.npz into individual
downsampled .npz files for fast CDF plotting.

Source: lc_latencies.npz contains pre-filtered LC latencies (category==1,
is_gc_write==0) keyed as {baseline}__{scenario}, values in microseconds.

Saves downsampled sorted latencies to preprocessed/{baseline}_{lat_wl}_{bw_wl}.npz.
"""

import os
import sys
import numpy as np

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
SOURCE_NPZ = os.path.join(BASE_DIR, 'lc_latencies.npz')
OUT_DIR = os.path.join(BASE_DIR, 'preprocessed')

BASELINES = ['large_zone', 'prediction', 'prediction_noiso', 'znsplus', 'ezns', 'biza']
LAT_WORKLOADS = ['ycsba', 'ycsbb', 'ycsbd']
BW_WORKLOADS = ['mlprep', 'terasort']

N_SAMPLE = 10000


def downsample_sorted(arr, n=N_SAMPLE):
    if len(arr) <= n:
        return arr
    idx = np.linspace(0, len(arr) - 1, n, dtype=np.int64)
    return arr[idx]


if __name__ == '__main__':
    if not os.path.exists(SOURCE_NPZ):
        print('Error: %s not found' % SOURCE_NPZ)
        sys.exit(1)

    print('Loading %s ...' % SOURCE_NPZ)
    data = np.load(SOURCE_NPZ)
    os.makedirs(OUT_DIR, exist_ok=True)

    for lat_wl in LAT_WORKLOADS:
        for bw_wl in BW_WORKLOADS:
            print('[%s + %s]' % (lat_wl, bw_wl))
            for bl in BASELINES:
                key = '%s__%s_%s' % (bl, lat_wl, bw_wl)
                if key not in data:
                    print('  [skip] %s not found in npz' % key)
                    continue
                lat = data[key]
                lat_sorted = np.sort(lat)
                result = downsample_sorted(lat_sorted)
                out_path = os.path.join(OUT_DIR, '%s_%s_%s.npz' % (bl, lat_wl, bw_wl))
                np.savez_compressed(out_path, lat=result)
                print('  %s: %d samples -> %d downsampled' % (key, len(lat), len(result)))

    print('Done. Preprocessed files in %s/' % OUT_DIR)
