# NexZNS Artifact Evaluation

This repository contains the artifact for **NexZNS**, including the **NexFS** SSD simulator and hardware runtime, pretrained **NexAgent** models, and automated scripts to reproduce the paper's evaluation figures.

---

## 1. Environment & Requirements

### Execution Modes

* **Simulation Mode (Default):** NexFS models SSD timing behavior and replays block traces using downloaded NexAgent predictions. No GPU or specialized SSD hardware is required. When validating results in simulation mode, compare overall performance trends against the paper—exact absolute measurements and rankings may vary.
* **Hardware Mode (Open-Channel SSD):** The paper evaluation used a 1 TB programmable OCSSD hosted on a server with 24 Intel Xeon E5-2687W v4 cores (3.0 GHz) and 96 GB RAM. Running in hardware mode requires a compatible OCSSD. We will provide the SSH credentials and access instructions for the dedicated evaluation host via HotCRP.

> [!WARNING]
> **Hardware mode erases flash blocks on startup.** Only on the dedicated evaluation host, edit [`nexfs/scripts/run_one.sh`](nexfs/scripts/run_one.sh) to change `"EMULATE_SDF_ACCESS":2` to `"EMULATE_SDF_ACCESS":0`. Leave this value set to `2` for simulation mode.

### Software & Host Resources

* **OS & Toolchain:** x86-64 Linux (tested on Ubuntu 20.04), Bash, Make, `g++` (C++17), and Boost.
* **Python Environment:** Python 3.8+ with `NumPy`, `pandas`, `Matplotlib`, and `PyMuPDF`.
* **Recommended Resources:** 16+ CPU cores, 96 GiB RAM, 60 GiB free disk space, and at least 20 GiB free in a writable, executable `/dev/shm`.

---

## 2. Installation & Execution

Run all commands below from the root directory of the cloned repository on Ubuntu.

### End-to-End Workflow

```bash
# 1. Install missing system/Python dependencies and build NexFS
./setup.sh --install

# 2. Download and verify workload traces and NexAgent predictions
./download_data.sh

# 3. Run the trace replays and generate the evaluation figures
./evaluate.sh full
```

### Build Utilities & Runtime Notes

* **Incremental setup:** If dependencies are already installed, run `./setup.sh` to build NexFS or `./setup.sh --check` to verify the environment.
* **Expected runtime:** Budget several hours on an idle host. A full run executes 25 sequential experiments (up to 400 seconds each) followed by postprocessing and plotting.
* **ML reference artifacts:** Trace replay consumes the downloaded predictions directly. The underlying [ML source code](ml/ml_model/) and [pretrained models](ml/pretrained/) are included in the repository for inspection and reference.

---

## 3. Evaluation & Expected Results

### Output Layout

`./evaluate.sh` writes all outputs under `results/`.

* `results/figures/` — PDF figures for comparison with the paper.
* `results/summary.csv` — Aggregated performance metrics across all runs.
* `results/raw/<system>_<workload>/` — Per-run configurations, metrics, and raw execution logs.

### Claim-to-Figure Mapping

| Figure | Evaluated Metric | Conclusion |
|---|---|---|
| **Fig. 9** | SSD bandwidth utilization | NexZNS achieves the highest utilization across all five workloads. |
| **Fig. 10** | I/O bandwidth normalized to ZNS | NexZNS leads on all five workloads, averaging 2.0× ZNS and 1.5× eZNS. |
| **Fig. 11** | P99 and P99.9 I/O latency | NexZNS achieves the lowest tail latency at both percentiles across all five workloads. |
| **Fig. 12** | YCSB-D foreground bandwidth (300 s) | NexZNS sustains higher bandwidth than both ZNS and eZNS. |
| **Fig. 15** | Predictor ablation (bandwidth & P99.9 latency) | Disabling bandwidth prediction causes the largest performance degradation. |
| **Fig. 16** | Bandwidth utilization (colocated workloads) | Isolation-aware placement improves utilization across all six workload pairs. |
| **Fig. 18** | F2FS utilization and tail latency | NexF2FS achieves higher utilization and lower P99/P99.9 latency than NexF2FS-Simple. |

### Reading the AE Results

* In **Figure 9**, eZNS leads on TPC-C and AuctionMark.
* **Figure 16** shows ground-truth labels in place of the missing NexZNS series.
* **Figure 18** leaves the full NexF2FS series blank because those measurements are unavailable.

### Regenerating Figures

Figures 10–12 use the replay results. Figure 12 covers foreground traffic only.
The `bars` command draws Figures 9, 15, 16, and 18 from the [figure inputs](figures/bars/inputs/).

```bash
# Redraw all figures from existing results
./evaluate.sh plot

# Generate results/figures/bar-charts.pdf
./evaluate.sh bars
```

> [!NOTE]
> To generate side-by-side comparisons against the published bar charts, place a copy of the paper at `paper.pdf` in the repository root before running the plotting scripts.

---

## 4. Experiment Customization

Override target systems, workloads, and replay duration via environment variables. Always pass a fresh output directory path for isolated comparisons:

```bash
SYSTEMS="zns nexzns" WORKLOADS="ycsb-a ycsb-d" REPLAY_SECONDS=300 \
  ./evaluate.sh full results/trial
```

### Configuration Parameters

| Parameter | Configuration Method | Default & Valid Options | Constraints & Notes |
|---|---|---|---|
| `SYSTEMS` | Environment variable | `zns znsplus ghostcache ezns nexzns` | Must include both `zns` and `nexzns`. |
| `WORKLOADS` | Environment variable | `ycsb-a ycsb-b ycsb-d tpcc auctionmark` | `ycsb-d` is required to plot Figure 12. |
| `REPLAY_SECONDS` | Environment variable | `400` | Maximum duration in seconds per run (stops earlier if the trace completes). |
| `data_cache_size` | [`run_one.sh`](nexfs/scripts/run_one.sh) | `4294967296` (4 GiB) | Host cache size in bytes. Keep identical across systems. |
| `periodic_sync_interval` | [`run_one.sh`](nexfs/scripts/run_one.sh) | `5` | File-system sync interval in seconds. Keep identical across systems. |
