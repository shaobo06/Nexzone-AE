#!/usr/bin/env python3
"""
Plot workload drift recovery timeline for YCSB-A.

Two-panel figure:
  Top:    P99 Latency (ms) vs Time (s)
  Bottom: Bandwidth (MB/s) vs Time (s) — with broken y-axis

Uses sliding (overlapping) windows on raw per-request CSVs.
Each plotted point is a true P99 / true BW over its window.
"""

import os
import numpy as np
import pandas as pd
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

matplotlib.rcParams.update({
    'font.size': 12,
    'font.family': 'serif',
    'axes.grid': True,
    'grid.alpha': 0.3,
})

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
DATA_DIR = os.path.join(BASE_DIR, 'raw_data')
PLOT_DIR = os.path.join(BASE_DIR, 'plot')
os.makedirs(PLOT_DIR, exist_ok=True)

DRIFT_START = 100    # seconds – workload drift begins
LEARNING_START = 160  # seconds – online learning begins
RETRAIN_COMPLETE = 400  # seconds – retraining converged

# Starting plot offset in seconds (skip initial transient)
PLOT_START_S = 40

# Sliding window size in seconds
WINDOW_S = 10

# Window overlap as fraction of WINDOW_S (0.0 = no overlap, 0.9 = 90% overlap)
OVERLAP_FRAC = 0.9

# Broken y-axis config for BW panel
BREAK_CENTER = 100   # center of the break region in seconds
BREAK_DEADZONE = 20  # width of dead zone in seconds (center ± half)

# (raw_csv, label, color, linestyle, linewidth)
SERIES = [
    ('final_ezns_raw',            'eZNS',                    "#3fa79a", '-',  2.0),
    ('final_drift_recovery_raw',  'NexZNS (Online Training)',"#df411a", '-',  2.0),
    ('final_retrained_ref_raw',   'NexZNS (Pretrained)',     '#3b5864', '--', 2.1),
]

# no_retrain only has pre-aggregated data
SERIES_PREAGG = [
    # ('no_retrain', 'NexFS (no retrain)', '#7f7f7f', '-', 1.2),
]


CACHE_DIR = os.path.join(BASE_DIR, 'preprocessed')


def _cache_path(raw_csv, window_s, overlap_frac):
    """Return path to cached result: preprocessed/w{window_s}_o{overlap_frac}/{raw_csv}.npz"""
    subdir = os.path.join(CACHE_DIR, f'w{window_s}_o{overlap_frac}')
    os.makedirs(subdir, exist_ok=True)
    return os.path.join(subdir, f'{raw_csv}.npz')


def compute_sliding(raw_csv, window_s, overlap_frac):
    """Compute P99 latency and bandwidth using sliding (overlapping) windows.
    Results are cached to preprocessed/w{window_s}_o{overlap_frac}/."""
    cache = _cache_path(raw_csv, window_s, overlap_frac)
    if os.path.exists(cache):
        print(f'  Cache hit: {os.path.relpath(cache, BASE_DIR)}')
        data = np.load(cache)
        return pd.DataFrame({
            'time_s': data['time_s'],
            'p99_us': data['p99_us'],
            'bw_mbs': data['bw_mbs'],
        })

    path = os.path.join(DATA_DIR, f'{raw_csv}.csv')
    print(f'  Loading {os.path.basename(path)} ...', end=' ', flush=True)
    df = pd.read_csv(path)
    print(f'{len(df)} requests')

    # Handle both time_us (old format) and time_s (new format)
    if 'time_us' in df.columns:
        time_s = df['time_us'].values / 1e6
    else:
        time_s = df['time_s'].values
    latency = df['latency_us'].values
    size = df['size_bytes'].values

    # Sort by time (should already be sorted, but be safe)
    order = np.argsort(time_s)
    time_s = time_s[order]
    latency = latency[order]
    size = size[order]

    t_max = time_s[-1]
    step_s = window_s * (1.0 - overlap_frac)

    centers = []
    p99s = []
    bws = []

    # Strategy: bin into fine step-sized non-overlapping bins, precompute
    # per-bin stats, then combine bins for each sliding window.
    n_bins = int(t_max / step_s) + 1
    bin_idx = np.minimum((time_s / step_s).astype(int), n_bins - 1)

    # Per-bin: sorted latencies for P99, sum of sizes for BW
    print(f'binning into {n_bins} step-bins ...', end=' ', flush=True)
    bin_lat_sorted = [None] * n_bins
    bin_size_sum = np.zeros(n_bins)
    bin_count = np.zeros(n_bins, dtype=int)

    # Group by bin
    sort_by_bin = np.argsort(bin_idx, kind='mergesort')
    bin_edges = np.searchsorted(bin_idx[sort_by_bin], np.arange(n_bins + 1))

    for b in range(n_bins):
        b0, b1 = bin_edges[b], bin_edges[b + 1]
        if b1 > b0:
            indices = sort_by_bin[b0:b1]
            bin_lat_sorted[b] = np.sort(latency[indices])
            bin_size_sum[b] = size[indices].sum()
            bin_count[b] = b1 - b0
    print('done')

    # Sliding window: each window spans bins_per_window consecutive step-bins
    bins_per_window = int(round(window_s / step_s))
    n_windows = n_bins - bins_per_window + 1

    # Cumulative size sum for O(1) BW
    cum_size = np.zeros(n_bins + 1)
    cum_size[1:] = np.cumsum(bin_size_sum)
    cum_count = np.zeros(n_bins + 1, dtype=int)
    cum_count[1:] = np.cumsum(bin_count)

    print(f'computing {n_windows} windows (P99 + BW) ...', end=' ', flush=True)
    for w in range(n_windows):
        b_start = w
        b_end = w + bins_per_window
        total_count = int(cum_count[b_end] - cum_count[b_start])
        if total_count == 0:
            continue

        centers.append(w * step_s)
        bws.append((cum_size[b_end] - cum_size[b_start]) / (window_s * 1e6))

        # P99: concatenate bin arrays, partition to find k-th element
        parts = [bin_lat_sorted[b] for b in range(b_start, b_end)
                 if bin_lat_sorted[b] is not None]
        combined = np.concatenate(parts) if len(parts) > 1 else parts[0]
        k = min(int(total_count * 0.99), total_count - 1)
        p99s.append(np.partition(combined, k)[k])
    print('done')

    result = pd.DataFrame({
        'time_s': centers,
        'p99_us': np.array(p99s),
        'bw_mbs': bws,
    })

    # Save to cache
    np.savez(cache, time_s=result['time_s'].values,
             p99_us=result['p99_us'].values, bw_mbs=result['bw_mbs'].values)
    print(f'  Cached -> {os.path.relpath(cache, BASE_DIR)}')

    return result


def load_preagg(stem):
    """Load pre-aggregated CSV (for datasets without raw data)."""
    path = os.path.join(DATA_DIR, f'{stem}.csv')
    df = pd.read_csv(path)
    if len(df) > 1 and df['count'].iloc[-1] < df['count'].iloc[-2] * 0.1:
        df = df.iloc[:-1]
    # Keep p99 in us
    return df


def draw_break_line(ax, side):
    """Draw a straight break line across the full width of the axis."""
    kwargs = dict(transform=ax.transAxes, color='k', clip_on=False, linewidth=0.8)
    y = 1.0 if side == 'top' else 0.0
    ax.plot([0, 1], [y, y], **kwargs)


def main():
    step_s = WINDOW_S * (1.0 - OVERLAP_FRAC)
    print(f'Window: {WINDOW_S}s, overlap: {OVERLAP_FRAC*100:.0f}%, step: {step_s:.2f}s')

    # Layout: 2 main rows (latency, bw) with bw split into broken axis pair
    fig = plt.figure(figsize=(7, 2.7))
    outer_gs = fig.add_gridspec(2, 1, height_ratios=[3, 2.6], hspace=0.35)
    ax_lat = fig.add_subplot(outer_gs[0])
    # Sub-gridspec for broken BW axis (tight spacing between top/bot)
    inner_gs = outer_gs[1].subgridspec(2, 1, height_ratios=[0.8, 2], hspace=0.05)
    ax_bw_top = fig.add_subplot(inner_gs[0], sharex=ax_lat)
    ax_bw_bot = fig.add_subplot(inner_gs[1], sharex=ax_lat)

    # Collect all series data
    all_dfs = []

    # Plot raw-derived series (shift time so x-axis starts at 0)
    for raw_csv, label, color, ls, lw in SERIES:
        df = compute_sliding(raw_csv, WINDOW_S, OVERLAP_FRAC)
        all_dfs.append(df)
        t = df['time_s'] - PLOT_START_S
        ax_lat.plot(t, df['p99_us'], label=label, color=color, linestyle=ls, linewidth=lw)
        ax_bw_top.plot(t, df['bw_mbs'], label=label, color=color, linestyle=ls, linewidth=lw)
        ax_bw_bot.plot(t, df['bw_mbs'], color=color, linestyle=ls, linewidth=lw)

    # Plot pre-aggregated series
    for stem, label, color, ls, lw in SERIES_PREAGG:
        df = load_preagg(stem)
        all_dfs.append(df)
        t = df['time_s'] - PLOT_START_S
        ax_lat.plot(t, df['p99_us'], label=label, color=color, linestyle=ls, linewidth=lw)
        ax_bw_top.plot(t, df['bw_mbs'], label=label, color=color, linestyle=ls, linewidth=lw)
        ax_bw_bot.plot(t, df['bw_mbs'], color=color, linestyle=ls, linewidth=lw)

    # Compute break y-limits from data (in shifted time)
    break_lo = BREAK_CENTER - BREAK_DEADZONE / 2 - PLOT_START_S
    break_hi = BREAK_CENTER + BREAK_DEADZONE / 2 - PLOT_START_S

    # Find min BW across all series for t < break_lo (pre-drift floor)
    # Find max BW across all series for t > break_hi (post-drift ceiling)
    pre_drift_min = float('inf')
    post_drift_max = 0
    for df in all_dfs:
        t = df['time_s'] - PLOT_START_S
        pre = df[t <= break_lo]['bw_mbs']
        post = df[t >= break_hi]['bw_mbs']
        if len(pre) > 0:
            pre_drift_min = min(pre_drift_min, pre.min())
        if len(post) > 0:
            post_drift_max = max(post_drift_max, post.max())

    # Bottom axis: 0 to post_drift_max * 1.1
    # Top axis: pre_drift_min * 0.9 to global max * 1.05
    global_bw_max = max(df['bw_mbs'].max() for df in all_dfs)
    bw_bot_ylim = (0, post_drift_max * 1.02)
    bw_top_ylim = (pre_drift_min * 0.95, global_bw_max * 1.05)

    ax_bw_bot.set_ylim(*bw_bot_ylim)
    ax_bw_bot.set_yticks([100, 200, 300])
    ax_bw_top.set_ylim(*bw_top_ylim)

    # Hide spines between the two BW axes
    ax_bw_top.spines['bottom'].set_visible(False)
    ax_bw_bot.spines['top'].set_visible(False)
    ax_bw_top.tick_params(bottom=False, labelbottom=False)

    # Draw break marks
    draw_break_line(ax_bw_top, 'bottom')
    draw_break_line(ax_bw_bot, 'top')

    # Latency axis limits
    max_p99 = max(df['p99_us'].max() for df in all_dfs)
    ax_lat.set_ylim(0, max_p99 * 1.2)
    ax_lat.set_yticks([0, 1000, 2000, 3000, 4000])

    # X limits (shifted so graph starts at 0)
    ax_bw_bot.set_xlim(0, 600 - PLOT_START_S)

    # Vertical lines for drift start and retrain complete (shifted)
    drift_x = DRIFT_START - PLOT_START_S
    learn_x = LEARNING_START - PLOT_START_S
    retrain_x = RETRAIN_COMPLETE - PLOT_START_S
    for ax in (ax_lat, ax_bw_top, ax_bw_bot):
        ax.axvline(x=drift_x, color='black', linestyle='--', linewidth=1.5, alpha=0.8)
        ax.axvline(x=learn_x, color='black', linestyle='--', linewidth=1.5, alpha=0.8)
        ax.axvline(x=retrain_x, color='black', linestyle='--', linewidth=1.5, alpha=0.8)
    ax_lat.text(drift_x + 3, max_p99 * 1.2 * 0.98, 'Drift', fontsize=11, va='top', ha='left', color='black')
    ax_lat.text(learn_x + 3, max_p99 * 1.2 * 0.98, 'Fine-tuning Start', fontsize=11, va='top', ha='left', color="black")
    ax_lat.text(retrain_x + 3, max_p99 * 1.2 * 0.98, 'Fine-tuning Complete', fontsize=11, va='top', ha='left', color='black')

    # Labels
    ax_lat.set_ylabel('P99 Latency\n(μs)')
    ax_bw_bot.set_ylabel('Bandwidth\n(MB/s)', y=0.65)
    ax_bw_bot.set_xlabel('Time (s)', labelpad=-1)
    fig.align_ylabels([ax_lat, ax_bw_bot])
    # ax_lat.set_title('Workload Drift Recovery (from TPCC to YCSB-A)', pad=18)

    # Legend (top panel, single row, no frame, below title)
    leg = ax_lat.legend(loc='upper center', fontsize=11, frameon=False,
                  ncol=len(SERIES) + len(SERIES_PREAGG),
                  bbox_to_anchor=(0.45, 1.32), handlelength=2.4)
    for line in leg.get_lines():
        line.set_linewidth(3)

    # Hide x tick labels on bw_top only (latency keeps xticks)
    ax_lat.tick_params(labelbottom=True)

    fig.tight_layout()
    for ext in ('pdf', 'png'):
        out = os.path.join(PLOT_DIR, f'drift_recovery_timeline.{ext}')
        fig.savefig(out, dpi=300, bbox_inches='tight')
        print(f'  -> {out}')
    plt.close(fig)


if __name__ == '__main__':
    main()
    print('Done.')
