"""Draw Figures 11, 17 and 19 from saved inputs and optionally check the paper."""

import argparse
from contextlib import nullcontext
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

import fitz
import numpy as np


ROOT = Path(__file__).resolve().parent
# Figure, zero-based page, input directory, output file, arrays, drawing streams
FIGURES = (
    (11, 9, "cdf_pack", "cdf_combined.pdf", 25, 6),
    (17, 10, "collocation", "cdf_collocation_combined.pdf", 36, 7),
    (19, 11, "workload_drift", "plot/drift_recovery_timeline.pdf", 3, 1),
)


def prepare(fig, directory, archive, source):
    for script in archive.glob("*.py"):
        shutil.copy2(script, directory)
    if source is None:
        shutil.copytree(archive / "preprocessed", directory / "preprocessed")
        return
    if fig == 11:
        for expected in (archive / "preprocessed").glob("*.npz"):
            name = expected.stem + ".dat"
            (directory / name).symlink_to((source / name).resolve(strict=True))
    elif fig == 17:
        (directory / "lc_latencies.npz").symlink_to(source.resolve(strict=True))
    else:
        (directory / "raw_data").symlink_to(source.resolve(strict=True))
        return  # The drift script computes and plots its own rolling statistics.
    subprocess.run([sys.executable, "preprocess.py"], cwd=directory, check=True)


def check_arrays(folder, archive, expected_count):
    def names(root):
        return {p.relative_to(root) for p in (root / "preprocessed").rglob("*.npz")}

    files = names(folder)
    if len(files) != expected_count or files != names(archive):
        raise ValueError(f"Incomplete set of arrays for {archive.name}")
    for path in sorted(files):
        with np.load(folder / path) as result, np.load(archive / path) as saved:
            if set(result) != set(saved):
                raise ValueError(f"Different fields in {path}")
            for field in saved:
                if not np.array_equal(result[field], saved[field]):
                    raise ValueError(f"Data mismatch in {path}, field {field}")


def streams(pdf, page, name):
    return [pdf.xref_stream(xref) for xref, key, *_ in pdf[page].get_xobjects()
            if key == name]


def check_pdf(fig, path, paper, page, count):
    reference = streams(paper, page, "Im19" if fig == 19 else "fullpage")
    with fitz.open(path) as pdf:
        plotted = ([pdf[0].read_contents()] if fig == 19
                   else streams(pdf, 0, "fullpage"))
    if len(reference) != count or any(not s for s in reference) or plotted != reference:
        raise ValueError(f"Figure {fig} drawing streams differ from the paper")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--paper", type=Path,
                        help="Check PDF drawing streams against the original paper")
    parser.add_argument("--out", type=Path, default=ROOT.parent / "results/figures/curves")
    parser.add_argument("--cdf-logs", type=Path, help="Directory of 25 .dat files")
    parser.add_argument("--lc-latencies", type=Path, help="Filtered lc_latencies.npz")
    parser.add_argument("--drift-data", type=Path, help="Directory of final_*_raw.csv files")
    args = parser.parse_args()
    sources = {11: args.cdf_logs, 17: args.lc_latencies, 19: args.drift_data}
    args.out.mkdir(parents=True, exist_ok=True)
    reference = fitz.open(args.paper) if args.paper else nullcontext()
    with reference as paper, TemporaryDirectory() as tmp:
        for fig, page, name, pdf, files, count in FIGURES:
            folder = Path(tmp) / name
            folder.mkdir()
            prepare(fig, folder, ROOT / name, sources[fig])
            script = "plot_drift.py" if fig == 19 else "plot_cdf.py"
            subprocess.run([sys.executable, script], cwd=folder, check=True)
            check_arrays(folder, ROOT / name, files)
            shutil.copyfile(folder / pdf, args.out / f"figure-{fig}.pdf")
            via = "rebuilt" if sources[fig] is not None else "saved"
            print(f"Figure {fig} used {files} {via} NPZ files.", flush=True)
            if paper is not None:
                check_pdf(fig, folder / pdf, paper, page, count)
                print(f"Matching PDF drawing streams {count}/{count}.", flush=True)


if __name__ == "__main__":
    main()
