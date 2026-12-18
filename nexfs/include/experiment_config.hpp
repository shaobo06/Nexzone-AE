#ifndef CONFIG_HPP
#define CONFIG_HPP

#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>

// for convenience
using json = nlohmann::json;

class ExperimentConfig {
public:
    // output tty
    std::string OUTPUT_CMD_TTY;
    // data cache size
    off_t data_cache_size;
    // periodic sync interval
    int periodic_sync_interval;
    // number of sbackground io threads
    int num_bg_iosubmit_threads;
    int num_posix_iosubmit_threads;
    int num_bg_iocomplete_threads;
    // open channel ssd / emulated SSD configurations
    std::string EMULATE_FILE_PREFIX;
    std::string USR_DIR;
    std::string BAD_BLOCK_FILE;
    int EMULATE_SDF_ACCESS;
    // baseline configurations
    std::string baseline_name;
    // run workload configuration
    std::string workload_name; // testfsmt, ycsb-a
    std::string trace_dir;
    std::string trace_cache_file_name;
    std::string ground_truth_dir;
    std::string workload_name_bw; // testfsmt, ycsb-a
    std::string trace_dir_bw;
    std::string trace_cache_file_name_bw;
    std::string ground_truth_dir_bw;
    int channel_bw;
    int channel_lat;
    int exec_type;
    double gc_high_waterm;
    double gc_low_waterm;
    int workload_cut;
    int parse_only;
    int stop_time;
    // Configurable GT bucket BW thresholds (MB/s).
    // Defaults match the original hardcoded values.
    double gt_bw_thresh_1 = 5.0;   // bucket 0→1 boundary
    double gt_bw_thresh_2 = 10.0;  // bucket 1→2 boundary
    double gt_bw_thresh_3 = 50.0;  // bucket 2→3 boundary
    // How many copies of each bandwidth thread to launch (default 1).
    int bw_thread_scale = 1;
    // Static-baseline zone channel width (channels per zone) for the large_zone
    // family. Default 2 = the paper's large_zone geometry (2 chl × 2 die). The
    // zone-size trade-off configs override this: 1 = narrow (1 chl × 2 die:
    // better isolation, lower BW), 8 = wide (8 chl × 2 die: higher BW, worse
    // isolation / higher tail latency).
    int static_zone_chl = 2;
    // Collocation static channel partition (only meaningful when exec_type==1):
    //   0 = both collocated workloads SHARE all 16 channels (interference →
    //       higher aggregate BW but the bandwidth workload clobbers the latency
    //       workload's tail = worse isolation).
    //   1 = PARTITION the 16 channels: latency workload (category 1) gets the
    //       first `channel_lat` channels, bandwidth workload (category 2) gets
    //       the next `channel_bw` channels (e.g. 8/8) → isolated (better tail)
    //       but each workload capped to its half of the device (lower BW).
    int colloc_partition = 0;
    // Misprediction handling (paper §3.3.1). When enabled, a background thread
    // periodically compares each file's RECENT bandwidth demand against the
    // bandwidth its zone was provisioned for. If they differ by more than
    // `mispredict_threshold` (alpha) AND the demand now maps to a different
    // channel-width tier, the file's FUTURE I/O is redirected (best-effort) to a
    // zone in the new tier — grow (wider) or shrink (narrower), no data
    // migration. A grow can fail if the wider tier's channels are exhausted.
    // Used to justify the paper's default alpha=0.30 via a threshold sweep
    // (lower alpha → more adjustments/oscillation; higher alpha → more
    // fragmentation / under- and over-provisioned zones).
    bool mispredict_enable = false;
    double mispredict_threshold = 0.30;  // alpha
    int mispredict_interval = 2;         // seconds between demand scans
    // Cap the total number of replayed I/O requests (0 = no cap). For workloads
    // whose trace does not complete within stop_time (e.g. tpcc), the run is
    // otherwise a race against the wall clock and the number of requests done
    // swings run-to-run, making BW/latency incomparable across configs. Capping
    // to a fixed request count makes every run replay the same trace prefix.
    long long request_cap = 0;
};

ExperimentConfig* _config;

ExperimentConfig* getExperimentConfig(std::string filename) {
    ExperimentConfig* config = new ExperimentConfig();
    std::ifstream file(filename);
    if (!file.is_open()) {
        std::cerr << "Could not open the file: " << filename << std::endl;
        return nullptr;
    }

    nlohmann::json json_data = json::parse(file);
    // json data = json::parse(f);

    try {
        config->OUTPUT_CMD_TTY = json_data["OUTPUT_CMD_TTY"];
        config->data_cache_size = json_data["data_cache_size"];
        config->periodic_sync_interval = json_data["periodic_sync_interval"];
        config->num_bg_iosubmit_threads = json_data["num_bg_iosubmit_threads"];
        config->num_posix_iosubmit_threads = json_data["num_posix_iosubmit_threads"];
        config->num_bg_iocomplete_threads = json_data["num_bg_iocomplete_threads"];
        config->EMULATE_FILE_PREFIX = json_data["EMULATE_FILE_PREFIX"];
        config->USR_DIR = json_data["USR_DIR"];
        config->BAD_BLOCK_FILE = json_data["BAD_BLOCK_FILE"];
        config->EMULATE_SDF_ACCESS = json_data["EMULATE_SDF_ACCESS"];
        config->baseline_name = json_data["baseline_name"];
        config->workload_name = json_data["workload_name"];
        config->trace_dir = json_data["trace_dir"];
        config->trace_cache_file_name = json_data["trace_cache_file_name"];
        config->ground_truth_dir = json_data["ground_truth_dir"];
        config->gc_high_waterm = json_data["gc_high_waterm"];
        config->gc_low_waterm = json_data["gc_low_waterm"];
        config->workload_cut = json_data["workload_cut"];
        config->parse_only = json_data["parse_only"];
        config->stop_time = json_data["stop_time"];
    } catch (nlohmann::json::exception& e) {
        std::cerr << "Error parsing the json file: " << e.what() << std::endl;
        return nullptr;
    }
    config->exec_type = 0;

    // Optional GT bucket thresholds (default to original values if absent)
    try {
        config->gt_bw_thresh_1 = json_data["gt_bw_thresh_1"];
        config->gt_bw_thresh_2 = json_data["gt_bw_thresh_2"];
        config->gt_bw_thresh_3 = json_data["gt_bw_thresh_3"];
    } catch (nlohmann::json::exception& e) {
        // Keep defaults (5, 10, 50)
    }
    try {
        config->bw_thread_scale = json_data["bw_thread_scale"];
    } catch (nlohmann::json::exception& e) {
        // Keep default (1)
    }

    try {
        config->static_zone_chl = json_data["static_zone_chl"];
    } catch (nlohmann::json::exception& e) {
        // Keep default (2 = large_zone geometry)
    }

    try {
        config->colloc_partition = json_data["colloc_partition"];
    } catch (nlohmann::json::exception& e) {
        // Keep default (0 = shared 16 channels)
    }

    try {
        config->mispredict_enable = json_data["mispredict_enable"];
    } catch (nlohmann::json::exception& e) {
        // Keep default (false = no misprediction handling)
    }
    try {
        config->mispredict_threshold = json_data["mispredict_threshold"];
    } catch (nlohmann::json::exception& e) {
        // Keep default (0.30 = paper alpha)
    }
    try {
        config->mispredict_interval = json_data["mispredict_interval"];
    } catch (nlohmann::json::exception& e) {
        // Keep default (2 seconds)
    }
    try {
        config->request_cap = json_data["request_cap"];
    } catch (nlohmann::json::exception& e) {
        // Keep default (0 = no request cap)
    }

    try {
        config->workload_name_bw = json_data["workload_name_bw"];
        config->trace_dir_bw = json_data["trace_dir_bw"];
        config->trace_cache_file_name_bw = json_data["trace_cache_file_name_bw"];
        config->ground_truth_dir_bw = json_data["ground_truth_dir_bw"];
        config->exec_type = 1;
        config->channel_bw = json_data["channel_bw"];
        config->channel_lat = json_data["channel_lat"];
    } catch (nlohmann::json::exception& e) {
        std::cerr << "This is not a collocated workload: " << e.what() << std::endl;
        config->workload_name_bw = "";
        config->trace_dir_bw = "";
        config->trace_cache_file_name_bw = "";
        config->ground_truth_dir_bw = "";
        config->channel_bw = 0;
        config->channel_lat = 0;
    }

    return config;
}

#endif
