#!/usr/bin/env python3
"""
Plot CDF of end-to-end I/O latency from preprocessed .npz files.
Run preprocess.py first to generate them.
"""

import os
import numpy as np
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.patches import Rectangle, ConnectionPatch

matplotlib.rcParams.update({
    'font.size': 12,
    'font.family': 'serif',
    'figure.figsize': (5, 4.5),  # overridden per-plot below
    'axes.grid': True,
    'grid.alpha': 0.3,
})

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
DATA_DIR = os.path.join(BASE_DIR, 'preprocessed')

BASELINES = [
    ('large_zone', 'ZNS'),
    ('znsplus',    'ZNS+'),
    ('biza',       'Ghost-Cache'),
    ('ezns',       'eZNS'),
    ('prediction', 'NexZNS'),
]

WORKLOADS = [
    ('ycsba',        'YCSB-A'),
    ('ycsbb',        'YCSB-B'),
    ('ycsbd',        'YCSB-D'),
    ('tpcc',         'TPCC'),
    ('auctionmark',  'Auctionmark'),
]

# Per-subplot overrides: wl_key -> bool
# If a key is absent, the label is shown by default.
SHOW_XLABEL = {
    # 'ycsba': False,
}
SHOW_YLABEL = {
    'ycsbb':       False,
    'ycsbd':       False,
    'tpcc':        False,
    'auctionmark': False,
}

# Per-subplot overrides for padding (inches): wl_key -> dict with any of
# 'left', 'right', 'top', 'bottom' keys. Unspecified keys use defaults.
PAD_OVERRIDE = {
    'ycsbb':       {'left': 0.38},
    'ycsbd':       {'left': 0.38},
    'tpcc':        {'left': 0.38},
    'auctionmark': {'left': 0.38},
}

# Per-subplot overrides for zoom-in inset y-ticks: wl_key -> list of ticks
ZOOM_YTICKS_OVERRIDE = {
    'ycsbb': [0, 10, 20, 30],
    'ycsbd': [0, 10, 20, 30],
    'tpcc': [0, 1, 2, 3],
}

# Per-subplot overrides for outer graph y-ticks: wl_key -> list of ticks
OUTER_YTICKS_OVERRIDE = {
    'ycsba': [0, 10, 20, 30],
    'ycsbb': [0, 100, 200, 300],
    'ycsbd': [0, 100, 200, 300],
}

COLORS = ['#1f77b4', '#2ca02c', '#d62728', '#9467bd', '#ff7f0e']
LINESTYLES = ['--', '-.', ':', '--', '-']


def plot_cdf(ax, lat_sorted, label, color, linestyle):
    cdf = np.linspace(0, 100, len(lat_sorted))
    ax.plot(cdf, lat_sorted, label=label, color=color, linestyle=linestyle, linewidth=1.5)


AXES_W, AXES_H = 2.1, 1.2          # fixed axes size in inches
PAD_LEFT, PAD_BOTTOM = 0.65, 0.52    # room for labels/ticks
PAD_RIGHT, PAD_TOP = 0.18, 0.3     # room for title


def make_figures(wl_key, workload):
    pad_ov = PAD_OVERRIDE.get(wl_key, {})
    pad_l = pad_ov.get('left', PAD_LEFT)
    pad_r = pad_ov.get('right', PAD_RIGHT)
    pad_b = pad_ov.get('bottom', PAD_BOTTOM)
    pad_t = pad_ov.get('top', PAD_TOP)
    fig_w = pad_l + AXES_W + pad_r
    fig_h = pad_b + AXES_H + pad_t
    fig = plt.figure(figsize=(fig_w, fig_h))
    fig.patch.set_alpha(0)
    ax = fig.add_axes([pad_l / fig_w, pad_b / fig_h, AXES_W / fig_w, AXES_H / fig_h])
    ax.patch.set_alpha(0)
    y_maxes = []
    all_series = []  # store (lat, color, linestyle) for inset re-plot
    for i, (bl_key, bl_label) in enumerate(BASELINES):
        path = os.path.join(DATA_DIR, '%s_%s.npz' % (bl_key, wl_key))
        if not os.path.exists(path):
            continue
        data = np.load(path)
        lat = data['all'] / 1000.0
        if len(lat) == 0:
            continue
        plot_cdf(ax, lat, bl_label, COLORS[i], LINESTYLES[i])
        all_series.append((lat, COLORS[i], LINESTYLES[i]))
        # mark p99 and p99.9 with crosses
        p99_idx = min(int(len(lat) * 0.99), len(lat) - 1)
        p999_idx = min(int(len(lat) * 0.999), len(lat) - 1)
        ax.plot(99, lat[p99_idx], 'x', color=COLORS[i], markersize=8, markeredgewidth=2)
        ax.plot(99.9, lat[p999_idx], 'x', color=COLORS[i], markersize=8, markeredgewidth=2)
        y_maxes.append(lat[p999_idx])

    ax.axvline(x=99, color='gray', linestyle='--', linewidth=1.4, dashes=(6, 2))
    ax.axvline(x=99.9, color='gray', linestyle='--', linewidth=1.4, dashes=(6, 2))
    ax.text(99.9, 1.01, '99.9%', transform=ax.get_xaxis_transform(),
            ha='center', va='bottom', fontsize=10, color='black', clip_on=False)
    ax.set_xlim(98, 100)
    ax.set_xticks([98, 98.5, 99, 99.5, 100])
    ax.set_xticklabels(['98', '98.5', '99', '99.5', '100'])
    ax.tick_params(axis='y', pad=1)
    outer_yticks = OUTER_YTICKS_OVERRIDE.get(wl_key)
    if outer_yticks is not None:
        ax.set_yticks(outer_yticks)
        y_top = max(y_maxes) * 1.1
        ax.set_ylim(0, y_top)
    elif y_maxes:
        y_top = max(y_maxes) * 1.1
        ax.set_ylim(0, y_top)
    if SHOW_XLABEL.get(wl_key, True):
        ax.set_xlabel('Percentile (%)', fontsize=14)
    if SHOW_YLABEL.get(wl_key, True):
        ax.set_ylabel('Latency (ms)', fontsize=14, labelpad=2)
    ax.set_title(workload)
    # legend is saved separately — not drawn on individual plots

    # Zoomed inset around the 99th percentile
    if all_series:
        # inset position: [left, bottom, width, height] in axes fractions (0-1)
        axins = ax.inset_axes([0.13, 0.21, 0.29, 0.72], zorder=10)
        zoom_p99_vals = []
        for lat, color, ls in all_series:
            cdf = np.linspace(0, 100, len(lat))
            axins.plot(cdf, lat, color=color, linestyle=ls, linewidth=1.2)
            p99_idx = min(int(len(lat) * 0.99), len(lat) - 1)
            zoom_p99_vals.append(lat[p99_idx])
            axins.plot(99, lat[p99_idx], 'x', color=color, markersize=6, markeredgewidth=1.5)
        # set zoom bounds around the 99th percentile
        zoom_x1, zoom_x2 = 98.8, 99.2
        zoom_y1 = 0
        zoom_y2 = max(zoom_p99_vals) * 1.2
        axins.set_xlim(zoom_x1, zoom_x2)
        zoom_yticks = ZOOM_YTICKS_OVERRIDE.get(wl_key)
        if zoom_yticks is not None:
            zoom_y2 = max(zoom_yticks[-1], zoom_y2)
            axins.set_yticks(zoom_yticks)
        axins.set_ylim(zoom_y1, zoom_y2)
        axins.axvline(x=99, color='gray', linestyle='--', linewidth=0.8)
        axins.set_xticks([99])
        axins.tick_params(labelsize=10, axis='y', pad=1)
        axins.tick_params(labelsize=8, axis='x', pad=0)
        axins.set_facecolor('white')
        axins.grid(True, alpha=0.3)
        rect = Rectangle((zoom_x1, zoom_y1), zoom_x2 - zoom_x1, zoom_y2 - zoom_y1,
                          fill=False, linestyle='-', linewidth=1, zorder=1)
        ax.add_patch(rect)
        for inset_x, main_x in [(zoom_x1, zoom_x1), (zoom_x2, zoom_x2)]:
            con = ConnectionPatch(
                xyA=(inset_x, zoom_y1), coordsA=axins.transData,
                xyB=(main_x, zoom_y2), coordsB=ax.transData,
                linestyle=(0, (6, 2)), linewidth=1, zorder=1)
            ax.add_artist(con)
    out_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'plot')
    os.makedirs(out_dir, exist_ok=True)
    out_pdf = os.path.join(out_dir, 'cdf_%s.pdf' % wl_key)
    out_png = os.path.join(out_dir, 'cdf_%s.png' % wl_key)
    fig.savefig(out_pdf, transparent=True)
    fig.savefig(out_png, dpi=300, transparent=True)
    plt.close(fig)
    print('  -> %s, %s' % (os.path.basename(out_pdf), os.path.basename(out_png)))


def save_legend():
    """Save a standalone horizontal legend as a separate PDF/PNG."""
    fig = plt.figure(figsize=(8, 0.4))
    lines = []
    for i, (_, bl_label) in enumerate(BASELINES):
        line, = fig.gca().plot([], [], label=bl_label, color=COLORS[i],
                               linestyle=LINESTYLES[i], linewidth=3)
        lines.append(line)
    fig.legend(handles=lines, loc='center', ncol=len(BASELINES), fontsize=12, frameon=False, handlelength=2.5)
    fig.gca().set_axis_off()
    out_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'plot')
    os.makedirs(out_dir, exist_ok=True)
    for ext in ('pdf', 'png'):
        out = os.path.join(out_dir, 'legend.%s' % ext)
        fig.savefig(out, bbox_inches='tight', pad_inches=0, dpi=300, transparent=True)
    plt.close(fig)
    print('  -> legend.pdf, legend.png')


def concat_combined():
    """Concatenate all 5 plots into a grid with legend using concat_pdf.py."""
    import subprocess
    concat_script = os.path.join(BASE_DIR, 'concat_pdf.py')
    out_dir = os.path.join(BASE_DIR, 'plot')
    inputs = []
    for wl_key, _ in WORKLOADS:
        inputs.append(os.path.join(out_dir, 'cdf_%s.pdf' % wl_key))
    legend = os.path.join(out_dir, 'legend.pdf')
    output = os.path.join(BASE_DIR, 'cdf_combined.pdf')
    cmd = ['python3', concat_script] + inputs + [
        '--layout', '1x5',
        '--legend', legend,
        '--legend-width', '0.5',
        '--gap', '-7',
        '--no-scale',
        '--legend-spacing', '-5',
        '-o', output,
    ]
    subprocess.run(cmd, check=True)


if __name__ == '__main__':
    if not os.path.isdir(DATA_DIR):
        print('Error: run preprocess.py first to generate preprocessed/ directory')
        exit(1)
    for wl_key, wl_name in WORKLOADS:
        print('[%s]' % wl_name)
        make_figures(wl_key, wl_name)
    print('[legend]')
    save_legend()
    print('[combined]')
    concat_combined()
    print('Done.')
