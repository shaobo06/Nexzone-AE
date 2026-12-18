"""Draw the NexZNS bar charts. Use --paper for side-by-side comparisons."""
import argparse
import csv
import json
from pathlib import Path

import numpy as np

from pair_pages import ChartBook
from paper_style import make_chart


ROOT = Path(__file__).resolve().parent
WL = ["ycsb-a", "ycsb-b", "ycsb-d", "tpcc", "auctionmark"]
WL_LABELS = ["YCSB-A", "YCSB-B", "YCSB-D", "TPC-C", "AuctionMark"]
SYS = ["large_zone", "znsplus", "biza", "ezns", "prediction"]
LABELS = ["ZNS", "ZNS+", "Ghost-Cache", "eZNS", "NexZNS"]


def read_table(name):
    return json.loads((ROOT / "inputs" / name).read_text())


def matrix(table, names, systems):
    return np.array([[table[system][name] for system in systems] for name in names], dtype=float)


def relative(a):
    if not np.all(a[..., 0] > 0):
        raise ValueError("The reference must be positive for normalization")
    return a / a[..., :1]


def table_charts(draw, ae=False):
    if not ae:
        keys = ["bandwidth", "isolation_level", "overwrite_ratio", "filesize"]
        data = matrix(read_table("figure8_constants.json"), keys, ["blk", "sys"])
        draw(8, ["Block I/O", "File system calls + block I/O"],
             ["Bandwidth", "Isolation level", "Overwrite frequency", "File size"],
             ["Accuracy (%)"], data, "The eight percentages come directly from figure8_constants.json. No model was rerun.")

    table = read_table("workloads.json")
    for n, key, unit, note in [
        (9, "channel", "Utilization (%)",
         "The input table gives half the paper's YCSB-A values. eZNS also differs for TPC-C and AuctionMark."),
        (10, "bandwidth", "Bandwidth relative to ZNS",
         "Normalized bars agree. YCSB-A ZNS bandwidth rounds to 94 MB/s in the input table and 188 MB/s in the paper."),
        (13, "gc", "Page copies relative to ZNS",
         "The normalized bars agree with the input table. The labels show the two values above the axis limit.")]:
        if ae and n != 9:
            continue  # Figure 10 comes from replay. Figure 13 is outside the AE suite.
        values = matrix(table[key], WL, SYS)
        draw(n, LABELS, WL_LABELS, [unit], values if n == 9 else relative(values),
             note, raw=values)

    table = read_table("breakdown.json")
    abls = ["prediction", "prediction_nobw", "prediction_nosz", "prediction_noow"]
    raw = np.array([matrix(table[k], ["ycsb-a", "ycsb-d", "tpcc"], abls)
                    for k in ("bandwidth", "tail_lat999", "gc")])
    draw(15,
         ["NexZNS", "Without bandwidth", "Without file size", "Without overwrite frequency"],
         ["YCSB-A", "YCSB-D", "TPC-C"], ["Bandwidth", "P99.9 latency", "Valid page copies"], relative(raw),
         "Each panel normalizes the input table to the full NexZNS predictor. Labels identify values above the axis limits.",
         raw=raw)

    mix = [a + "_" + b for a in WL[:3] for b in ("mlprep", "terasort")]
    groups = [a + "\n" + b for a in WL_LABELS[:3] for b in ("ML Prep", "TeraSort")]
    table = read_table("collocation.json")
    raw = matrix(table["channel"], mix, SYS[:4] + ["prediction_noiso", "ground_truth"])
    draw(16, LABELS[:4] + ["Without isolation", "Ground truth"],
         groups, ["Utilization (%)"], raw,
         "The sixth series uses ground-truth labels. The input table lacks the NexZNS prediction series.")

    f2fs = read_table("f2fs.json")
    raw = np.array([matrix(f2fs[k], ["ycsb-a", "ycsb-b", "auctionmark"], ["large_zone", "prediction"])
                    for k in ("tail_lat99", "tail_lat999", "channel")])
    data = raw.copy()
    data[:2] = relative(raw[:2])
    pad = ((0, 0), (0, 0), (0, 1))
    draw(18, ["ZNS", "Prediction", "Full series unavailable"],
         ["YCSB-A", "YCSB-B", "AuctionMark"], ["P99 latency / ZNS", "P99.9 latency / ZNS", "Utilization (%)"],
         np.pad(data, pad, constant_values=np.nan),
         "The input table supplies ZNS and a prediction series mapped to NexF2FS-Simple. Full NexF2FS measurements are unavailable.",
         raw=np.pad(raw, pad, constant_values=np.nan))


def fresh_charts(draw, path):
    if (path / "raw").is_dir():
        path = path / "raw"
    systems = ["zns", "znsplus", "ghostcache", "ezns", "nexzns"]
    metrics = {}
    for wl in WL:
        for bl in systems:
            folder = path / f"{bl}_{wl}"
            if not (folder / "metrics.json").is_file():
                continue
            cfg = json.loads((folder / "cfg.json").read_text())
            if (cfg["workload_name"] != wl or cfg["baseline_name"] != SYS[systems.index(bl)]
                    or cfg["EMULATE_SDF_ACCESS"] != 2
                    or (bl == "nexzns" and Path(cfg["ground_truth_dir"]).name != "dnn_prediction.npy")):
                raise ValueError(f"Check settings in {folder}")
            metrics[bl, wl] = json.loads((folder / "metrics.json").read_text())
    keep = [wl for wl in WL if any((bl, wl) in metrics for bl in systems)]
    have = [bl for bl in systems if any((bl, wl) in metrics for wl in WL)]
    if not keep or any((bl, wl) not in metrics for wl in keep for bl in have) or "zns" not in have:
        raise ValueError("Supply a complete rectangle of simulations that includes ZNS")
    bi, wi = [systems.index(b) for b in have], [WL.index(w) for w in keep]
    for n, key, unit in [(10, "device_mbs", "Bandwidth relative to ZNS"),
                         (13, "gc_valid_page_copies", "Page copies relative to ZNS")]:
        raw = np.array([[metrics[b, w][key] for b in have] for w in keep], float)
        if not np.all(raw[:, 0] > 0):
            print(f"Figure {n} skipped because at least one ZNS reference is zero")
            continue
        note = "One simulation per system and workload. Unmeasured groups and systems are blank."
        if len(keep) == 1:
            note = f"Only {WL_LABELS[wi[0]]} was run locally. Blank positions indicate missing measurements."
        draw(n, [LABELS[j] for j in bi], [WL_LABELS[j] for j in wi], [unit],
             relative(raw), note, raw=raw, prefix="local", subset=np.ix_(wi, bi))


def render(reference, book, writer):
    def fmt(v):
        return "" if not np.isfinite(v) else f"{v:.10g}"

    def draw(n, series, groups, panels, data, note, raw=None, prefix="figure", subset=None):
        file_id = f"{prefix}-{n}"
        shape = (len(panels), len(groups), len(series))
        data = np.asarray(data).reshape(shape)
        raw = data if raw is None else raw.reshape(shape)
        # Render from the inputs before comparing the paper's bar heights.
        chart = make_chart(n, data, raw, subset)
        book.add(n, file_id, chart, "AE result", note)
        target = reference.get(n)
        if subset is not None and target is not None:
            target = target[subset]
        ref = np.full(shape, np.nan) if target is None else target.reshape(shape)
        if n == 16 and target is not None:
            ref = ref.copy()
            ref[:, :, -1] = np.nan  # The paper used a different predictor.
        err = np.abs(ref - data)
        if target is not None:
            print(f"{file_id} matches {np.sum(err < .0005)}/{np.isfinite(err).sum()} comparable values")
        for p, label in enumerate(panels):
            for j, name in enumerate(series):
                for i, group in enumerate(groups):
                    writer.writerow([file_id, label, group.replace("\n", " "), name,
                                     fmt(raw[p, i, j]), fmt(data[p, i, j]), fmt(ref[p, i, j]), fmt(err[p, i, j])])
    return draw


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--paper", type=Path, help="Show the paper's charts beside the AE results")
    sources = parser.add_mutually_exclusive_group()
    sources.add_argument("--results", type=Path, help="Plot only this directory of run_one.sh outputs")
    sources.add_argument("--include-local", type=Path, help="Append run_one.sh outputs to the table comparisons")
    sources.add_argument("--ae", action="store_true", help="Draw Figures 9, 15, 16 and 18 from the experiment tables")
    parser.add_argument("--out", type=Path, help="Output folder")
    args = parser.parse_args()
    out = args.out or (ROOT.parents[1] / "results/figures" /
                       ("local" if args.results else "bars"))
    out.mkdir(parents=True, exist_ok=True)
    reference = {}
    if args.paper:
        from targets import targets
        reference = targets(args.paper)
    book = ChartBook(out, args.paper)
    with (out / "bar-values.csv").open("w", newline="") as f:
        writer = csv.writer(f)
        writer.writerow(["chart", "metric", "group", "series", "source_value",
                         "display_value", "paper_estimate", "absolute_difference"])
        draw = render(reference, book, writer)
        if args.results:
            fresh_charts(draw, args.results)
        elif args.ae:
            table_charts(draw, ae=True)
        else:
            table_charts(draw)
            if args.include_local:
                fresh_charts(draw, args.include_local)
    book.save()


if __name__ == "__main__":
    main()
