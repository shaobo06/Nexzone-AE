"""Draw Figures 10, 11 and the foreground curves of 12 from run_one.sh outputs."""
import argparse
import json
from pathlib import Path

import numpy as np
import pandas as pd

from bars.paper_style import make_chart
from bars.pair_pages import paper_charts, pair
from cdf_pack.plot_cdf import BASELINES, COLORS, LINESTYLES, WORKLOADS
import matplotlib.pyplot as plt


SYSTEMS = ["zns", "znsplus", "ghostcache", "ezns", "nexzns"]
WORK = ["ycsb-a", "ycsb-b", "ycsb-d", "tpcc", "auctionmark"]
PCT = np.linspace(98, 100, 2001)


def read_requests(folder, metrics, timeline):
    """Use the parser's foreground filter and 16 KiB pages, in bounded chunks."""
    dump, = folder.glob("dumpreq.dat.*.gz")
    hist = []
    pages = np.zeros(300)
    start = None
    for df in pd.read_csv(dump, header=None, sep=r"\s+", usecols=[1, 8, 9, 16, 17],
                          chunksize=500_000, dtype=np.int64):
        if start is None:
            start = df[8].min()
        fg = df[df[16] == 0]
        latency = fg[9] - fg[8]
        hist.append(latency[latency >= 0].value_counts(sort=False))
        if timeline:
            flash = fg[fg[17] != -1]
            sec = (flash[9] - start) // 1_000_000
            keep = (sec >= 0) & (sec < len(pages))
            pages += np.bincount(sec[keep], weights=flash[1][keep], minlength=len(pages))

    # Linear interpolation at fractional ranks matches numpy.percentile without
    # expanding the histogram back into hundreds of millions of requests.
    cumulative = pd.concat(hist).groupby(level=0, sort=True).sum().cumsum()
    values, counts = cumulative.index.to_numpy(), cumulative.to_numpy()
    rank = (counts[-1] - 1) * (PCT / 100)
    lo = values[np.searchsorted(counts, np.floor(rank), side="right")]
    hi = values[np.searchsorted(counts, np.ceil(rank), side="right")]
    us = lo + (hi - lo) * (rank - np.floor(rank))
    if not np.allclose(us[[1000, 1900]], [metrics["p99_us"], metrics["p999_us"]]):
        raise ValueError(f"Latency percentiles disagree with metrics.json in {folder}")
    return us / 1000, pages[:int(metrics["duration_s"])] / 64


def draw_latency(curves, path):
    workloads = sorted({w for w, _ in curves})
    fig, axes = plt.subplots(1, len(workloads), figsize=(3 * len(workloads), 2.35),
                             squeeze=False)
    for ax, w in zip(axes[0], workloads):
        inset = ax.inset_axes([.18, .33, .27, .58])
        tails, zoom = [], []
        for i, (_, label) in enumerate(BASELINES):
            if (w, i) not in curves:
                continue
            ms = curves[w, i]
            tails.append(ms[1900])
            zoom.append(ms[1000])
            for a in (ax, inset):
                a.plot(PCT, ms, LINESTYLES[i], color=COLORS[i], label=label, lw=1.3)
                a.plot([99, 99.9], ms[[1000, 1900]], "x", color=COLORS[i])
        for x in (99, 99.9):
            ax.axvline(x, ls="--", color="gray", lw=.8)
        ax.text(.98, 1.015, "99.9%", transform=ax.transAxes, ha="right", va="bottom", fontsize=7)
        ax.set(xlim=(98, 100), ylim=(0, max(tails)*1.15), xlabel="Percentile (%)",
               title=WORKLOADS[w][1], xticks=[98, 98.5, 99, 99.5, 100])
        ax.tick_params(labelsize=8)
        inset.set(xlim=(98.8, 99.2), ylim=(0, max(zoom)*1.2), xticks=[99])
        inset.tick_params(labelsize=6, pad=1)
    axes[0, 0].set_ylabel("Latency (ms)")
    fig.legend(*axes[0, 0].get_legend_handles_labels(), ncol=len(SYSTEMS),
               loc="upper center", frameon=False, fontsize=9)
    fig.tight_layout(rect=(0, 0, 1, .93), pad=.65)
    fig.savefig(path, bbox_inches="tight")
    plt.close(fig)


def draw_timeline(series, out):
    fig, ax = plt.subplots(figsize=(6, 1.9))
    for name, color, style in (("ZNS", "#264653", "-"), ("NexZNS", "#bb3e03", "-"),
                               ("eZNS Foreground IO", "#f4a261", "--")):
        if name in series:
            ax.plot(series[name], style, label=name, color=color, lw=1.4)
    ax.set(xlabel="Time (s)", ylabel="Bandwidth\n(MB/s)", xlim=(0, max(map(len, series.values()))))
    ax.set_ylim(bottom=0)
    ax.legend(loc="lower center", bbox_to_anchor=(.5, 1), fontsize=9, frameon=False, ncol=3)
    fig.savefig(out / "figure-12.pdf", bbox_inches="tight")
    plt.close(fig)
    pd.DataFrame({k: pd.Series(v) for k, v in series.items()}).to_csv(
        out / "figure-12.csv", index_label="second")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results", type=Path, nargs="?", default=Path("results"))
    parser.add_argument("--paper", type=Path, help="Add a side-by-side Figure 10 comparison")
    args = parser.parse_args()
    # Older runs put the workload folders directly in the output directory.
    inputs = args.results / "raw"
    if not inputs.is_dir():
        inputs = args.results
    runs = {(w, i): inputs / f"{system}_{wl}"
            for w, wl in enumerate(WORK) for i, system in enumerate(SYSTEMS)
            if (inputs / f"{system}_{wl}").is_dir()}
    systems = {i for _, i in runs}
    workloads = {w for w, _ in runs}
    if not {0, 4} <= systems or len(runs) != len(systems) * len(workloads):
        parser.error("Include ZNS, NexZNS and the same systems for each workload.")
    raw = np.full((1, len(WORK), len(SYSTEMS)), np.nan)
    rows, curves, series = [], {}, {}
    settings = set()
    for (w, i), folder in runs.items():
        print(f"Reading {folder}", flush=True)
        cfg = json.loads((folder / "cfg.json").read_text())
        m = json.loads((folder / "metrics.json").read_text())
        settings.add(tuple(cfg[k] for k in ("EMULATE_SDF_ACCESS", "stop_time", "data_cache_size",
                                             "periodic_sync_interval", "gc_high_waterm", "gc_low_waterm")))
        if (cfg["workload_name"] != WORK[w] or cfg["baseline_name"] != BASELINES[i][0]
                or cfg["EMULATE_SDF_ACCESS"] not in (0, 2) or len(settings) > 1
                or (i == 4 and Path(cfg["ground_truth_dir"]).name != "dnn_prediction.npy")):
            raise ValueError(f"Check the system, workload and replay settings in {folder}")
        raw[0, w, i] = m["device_mbs"]
        if not np.isfinite(m["device_mbs"]) or m["device_mbs"] <= 0:
            raise ValueError(f"Invalid device bandwidth in {folder}")
        timeline = WORK[w] == "ycsb-d" and SYSTEMS[i] in ("zns", "nexzns", "ezns")
        curves[w, i], bw = read_requests(folder, m, timeline)
        if timeline and len(bw):
            series["eZNS Foreground IO" if SYSTEMS[i] == "ezns" else BASELINES[i][1]] = bw
        rows.append(dict(workload=WORK[w], system=SYSTEMS[i], duration_s=m["duration_s"],
                         device_mbs=m["device_mbs"], bandwidth_vs_zns=m["device_mbs"]/raw[0, w, 0],
                         p99_us=m["p99_us"], p999_us=m["p999_us"]))

    out = args.results / "figures"
    out.mkdir(exist_ok=True)
    summary = pd.DataFrame(rows)
    summary.to_csv(args.results / "summary.csv", index=False)
    print(summary.round(3).to_string(index=False))
    chart = make_chart(10, raw / raw[:, :, :1], raw)
    (out / "figure-10.pdf").write_bytes(chart)
    if args.paper:
        import fitz
        mode = "Simulated" if cfg["EMULATE_SDF_ACCESS"] == 2 else "OCSSD"
        with paper_charts(args.paper) as paper, fitz.open(stream=chart, filetype="pdf") as plot:
            with pair(10, paper, plot, "AE result", f"{mode} replay. Each workload is normalized to ZNS. Blank positions were not measured.") as doc:
                doc.save(out / "figure-10-comparison.pdf")
    draw_latency(curves, out / "figure-11.pdf")
    if series:
        draw_timeline(series, out)
    print(f"Saved {out}")


if __name__ == "__main__":
    main()
