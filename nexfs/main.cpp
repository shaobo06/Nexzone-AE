#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <iostream>
#include <experimental/filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <regex>
#include <unordered_map>
#include <thread>
#include <iomanip>
#include <vector>
#include <csignal>
#include <cstdlib>
#include <stdlib.h>
#include <sstream>

#include <include/barrier.hpp>
#include <include/trace_io.hpp>
#include <include/utils.hpp>
#include <include/filesystem.hpp>

#include <boost/archive/text_oarchive.hpp>
#include <boost/archive/text_iarchive.hpp>
#include <boost/serialization/serialization.hpp>
#include <boost/serialization/vector.hpp>
#include <boost/serialization/string.hpp>
#include <boost/serialization/unordered_map.hpp>

#include <xtensor.hpp>
#include <xtensor/io/xnpy.hpp>

#define MAX_COALESCING_SIZE 16384 * 16
#define INT_MAX 2147483647


// one thread for replaying the trace
// thread_type = 1 for latency-critical thread, thread_type = 2 for bandwidth-intensive thread
// Total replayed I/O requests across all trace threads, for the optional
// request_cap (see ExperimentConfig::request_cap). Stops the run at a fixed
// amount of work so clock-limited workloads (tpcc) replay the same trace prefix
// every run instead of a wall-clock-dependent, variable number of requests.
std::atomic<long long> g_io_replayed{0};

void background_trace_thread(xt::xarray<double> replay_requests, NexBarrier* barrier, double sync_start_time, int thread_type, int thread_instance) {
    // Simulate some work with the trace file
    // ******* define necessary variables ********
    int total_request = replay_requests.shape()[0];
    double pid = (replay_requests)(5);
    double this_start_time = (replay_requests)(0, 0);

    // When the bandwidth workload is replayed by multiple threads (bw_thread_scale),
    // each copy gets a distinct file-name suffix so the copies touch DISJOINT files
    // (distinct inodes/pages) instead of re-reading the same cached working set.
    // Without this, all copies hit the same ~85%-cached files and terasort's device
    // bandwidth plateaus (~540 MB/s) no matter how many threads; with it, each copy
    // adds a fresh working set so device BW scales with thread count.
    std::string fsuffix = (thread_instance > 0) ? ("_i" + std::to_string(thread_instance)) : "";

    std::unordered_map<double, int> fname2fd;
    char* buf = (char*) NexFS::allocateAlignedBuffer(16384 * 4096);
    // ******* trace replay ********
    // printf("DEBUG: thread pid %lf launched, total requests %d, thread type %d, start time %lf, sync start time %lf\n", pid, total_request, thread_type, this_start_time, sync_start_time);
    // Phase 2a/2c: replay traces are now (N, 7) where col 5 = open_flags and
    // col 6 = fadvise advice. Older (N, 5) traces still load (xtensor keeps
    // the shape) so we read the wider columns only when present.
    bool has_flag_cols = (replay_requests.shape().size() > 1 &&
                          replay_requests.shape()[1] >= 7);
    for (int i = 0; i < total_request; i++) {
        if (NexFS::stop_flag) {
            // printf("DEBUG: thread %lf stopped\n", pid);
            return;
        }
        // get the op type
        int op_type = (int)((replay_requests)(i, 1));
        double hashed_fname;
        int fd, iosize, offset;
        int open_flags_col = 0;
        int fadvise_advice = 0;
        switch (op_type) {
            case 0: // read
            case 1: // pread64
            case 2: // write
            case 3: // pwrite64
            case 4: // openat
                hashed_fname = (replay_requests)(i, 2);
                if (op_type == 4 && has_flag_cols) {
                    open_flags_col = (int)((replay_requests)(i, 5));
                }
                if (fname2fd.find(hashed_fname) == fname2fd.end()) {
                    // the file is not opened yet
                    std::string fname = "/" + std::to_string(hashed_fname) + fsuffix;
                    int fd = NexFS::open(fname.c_str(), open_flags_col);
                    NexFS::record_inode_file_mapping(fd, std::to_string(hashed_fname));
                    setInodeCategory(fd, thread_type);
                    fname2fd[hashed_fname] = fd;
                    _iomonitor->update_inode_mapping(fd, fname);
                } else if (op_type == 4 && open_flags_col != 0) {
                    // File already open but this openat carries new flag
                    // bits — record them so the CSV reflects every open's
                    // bitfield, matching nexzns parser semantics.
                    fd = fname2fd[hashed_fname];
                    NexFS::update_file_stats_on_open(
                        fd, open_flags_col,
                        NexFS::public_get_current_time_microseconds());
                }
                // TODO change this to hashed fname and uncomment this
                if (op_type == 4) { break; }
                fd = fname2fd[hashed_fname];
                iosize = (int)((replay_requests)(i, 3));
                offset = (int)((replay_requests)(i, 4));
                // TODO do the coalescing in trace pre-processing
                if (op_type == 0 || op_type == 1) {
                    // printf("DEBUG: thread %lf request count %d / %d read filename %lf trace_fd %d nexfs_fd %d size %d offset %d\n", pid, i, total_request, hashed_fname, -1, fd, iosize, offset);
                    off_t read_offset = (offset + 16384) / 16384 * 16384;
                    NexFS::read(fd, buf, iosize, offset, 1, thread_type);
                    // printf("DEBUG: thread %lf read %d %d finished\n", pid, fd, iosize);
                } else if (op_type == 2 || op_type == 3) {
                    // printf("DEBUG: thread %lf request count %d / %d write filename %lf trace_fd %d nexfs_fd %d size %d offset %d\n", pid, i, total_request, hashed_fname, -1, fd, iosize, offset);
                    NexFS::write(fd, buf, iosize, offset, thread_type);
                }
                // Optional fixed-work cap: stop once a fixed number of I/O
                // requests have been replayed (so every run does identical work).
                if ((op_type == 0 || op_type == 1 || op_type == 2 || op_type == 3)
                    && _config->request_cap > 0
                    && g_io_replayed.fetch_add(1) + 1 >= _config->request_cap) {
                    NexFS::stop_flag = true;
                }
                break;
            case 5: // fadvise (only valid on the regenerated (N,7) traces)
                if (!has_flag_cols) break;
                hashed_fname = (replay_requests)(i, 2);
                if (fname2fd.find(hashed_fname) == fname2fd.end()) {
                    std::string fname = "/" + std::to_string(hashed_fname) + fsuffix;
                    int new_fd = NexFS::open(fname.c_str(), 0);
                    NexFS::record_inode_file_mapping(new_fd, std::to_string(hashed_fname));
                    setInodeCategory(new_fd, thread_type);
                    fname2fd[hashed_fname] = new_fd;
                    _iomonitor->update_inode_mapping(new_fd, fname);
                }
                fd = fname2fd[hashed_fname];
                fadvise_advice = (int)((replay_requests)(i, 6));
                NexFS::fadvise64(fd, 0, 0, fadvise_advice);
                break;
            case 11: // unlink
                hashed_fname = (replay_requests)(i, 2);
                if (fname2fd.find(hashed_fname) == fname2fd.end()) {
                    // the file is not opened yet
                    std::string fname = "/" + std::to_string(hashed_fname) + fsuffix;
                    int fd = NexFS::open(fname.c_str(), 0);
                    NexFS::record_inode_file_mapping(fd, std::to_string(hashed_fname));
                    setInodeCategory(fd, thread_type);
                    fname2fd[hashed_fname] = fd;
                }
                // TODO change this to hashed fname and uncomment this
                fd = fname2fd[hashed_fname];
                NexFS::unlink(fd);
                break;
            default:
                // printf("DEBUG: thread %lf unknown operation %d\n", pid, op_type);
                break;
        }
    }
}

int main(int argc, char* argv[]) {
    // Setup signal handler so we can terminate the program with control-C
    std::signal(SIGINT, signalHandler);
    // Usage: ./main <configuration_file_dir>
    if (argc != 3) {
        std::cerr << "Usage: " << argv[0] << " <configuration_file_dir> <output_folder>" << std::endl;
        return 1;
    }
    char* config_file_dir = argv[1];
    char* output_folder = argv[2];
    std::string output_folder_str = std::string(output_folder);
     // Get the configuration files for this experiment
    _config = getExperimentConfig(std::string(config_file_dir));
    // if exec_type is 0, we are running sigle workload, otherwise we are running workload collocation
    printf("exec_type: %d, 0 for single workload, 1 for collocation\n", _config->exec_type);
    if (_config->exec_type == 0) {
        // Step 1: Parse the traces
        printf("Loading Trace Files.\n");
        std::vector<xt::xarray<double>> replay_traces;
        get_replay_traces(_config->trace_dir, replay_traces);
        // Step 2: Syncronize the timestamp accross different threads
        double sync_start_time = -1;
        for (int i = 0; i < replay_traces.size(); i++) {
            if (replay_traces[i].shape()[0] == 0) {
                printf("DEBUG: replay trace %d is empty\n", i);
                continue;
            }
            double start_time_double = replay_traces[i](0, 0);
            if (sync_start_time == -1 || start_time_double < sync_start_time) {
                sync_start_time = start_time_double;
            }
        }
        printf("sync start time: %lld\n", sync_start_time);
        // Step 3: Create threads to replay the traces
        std::vector<std::thread> threads;
        // ***** barrier to synchronize the threads *****
        NexBarrier* barrier = new NexBarrier(replay_traces.size());
        // ***** start the file system *****
        NexFS::fsinit(_config);
        for (const auto& replay_trace : replay_traces) {
            if (replay_trace.shape()[0] == 0) {
                continue;
            }
            threads.push_back(std::thread(background_trace_thread, replay_trace, barrier, sync_start_time, 1, 0));
        }
        for (auto& thread : threads) {
            thread.join();
        }
    } else if (_config->exec_type == 1) {
        // Step 1: Parse the traces
        printf("Loading Trace Files.\n");
        std::vector<xt::xarray<double>> replay_traces_lat;
        get_replay_traces(_config->trace_dir, replay_traces_lat);
        std::vector<xt::xarray<double>> replay_traces_bw;
        get_replay_traces(_config->trace_dir_bw, replay_traces_bw);
        // Step 2: Syncronize the timestamp accross different threads
        double sync_start_time_lat = -1;
        for (int i = 0; i < replay_traces_lat.size(); i++) {
            if (replay_traces_lat[i].shape()[0] == 0) {
                printf("DEBUG: replay trace %d is empty\n", i);
                continue;
            }
            double start_time_double = replay_traces_lat[i](0, 0);
            if (sync_start_time_lat == -1 || start_time_double < sync_start_time_lat) {
                sync_start_time_lat = start_time_double;
            }
        }
        printf("sync start time Latency: %lld\n", sync_start_time_lat);
        double sync_start_time_bw = -1;
        for (int i = 0; i < replay_traces_bw.size(); i++) {
            if (replay_traces_bw[i].shape()[0] == 0) {
                printf("DEBUG: replay trace %d is empty\n", i);
                continue;
            }
            double start_time_double = replay_traces_bw[i](0, 0);
            if (sync_start_time_bw == -1 || start_time_double < sync_start_time_bw) {
                sync_start_time_bw = start_time_double;
            }
        }
        printf("sync start time Bandwidth: %lld\n", sync_start_time_bw);
        // Step 3: Create threads to replay the traces
        std::vector<std::thread> threads_lat;
        std::vector<std::thread> threads_bw;
        // ***** barrier to synchronize the threads *****
        NexBarrier* barrier_lat = new NexBarrier(replay_traces_lat.size());
        NexBarrier* barrier_bw = new NexBarrier(replay_traces_bw.size());
        // ***** start the file system *****
        NexFS::fsinit(_config);
        // ***** start the latency threads *****
        for (const auto& replay_trace_lat : replay_traces_lat) {
            if (replay_trace_lat.shape()[0] == 0) {
                continue;
            }
            threads_lat.push_back(std::thread(background_trace_thread, replay_trace_lat, barrier_lat, sync_start_time_lat, 1, 0));
        }
        for (int scale = 0; scale < _config->bw_thread_scale; scale++) {
            for (const auto& replay_trace_bw : replay_traces_bw) {
                if (replay_trace_bw.shape()[0] == 0) {
                    continue;
                }
                // Pass `scale` as the thread instance so each replay copy uses a
                // distinct file-name suffix (disjoint working sets -> device BW
                // scales with bw_thread_scale instead of re-hitting cached files).
                threads_bw.push_back(std::thread(background_trace_thread, replay_trace_bw, barrier_bw, sync_start_time_bw, 2, scale));
            }
        }
        printf("Launched %zu BW threads (scale=%d)\n", threads_bw.size(), _config->bw_thread_scale);
        for (auto& thread : threads_lat) {
            thread.join();
        }
        for (auto& thread : threads_bw) {
            thread.join();
        }
    } else {
        printf("Unsupported workload execution type: %i\n", _config->exec_type);
        return 1;
    }

    printf("All threads finished. Dumping request profiling ....\n");
    NexFS::stop_flag = true;
    NexFS::stop_lock.lock();

    // Phase 1e: per-file ML telemetry now runs for every baseline so the
    // CSV is collected on the actual NexFS execution being studied.
    {
        NexFS::file_io_stats_lock.lock_shared();
        std::vector<int> all_tracked_inodes;
        for (auto& kv : NexFS::file_io_stats) {
            all_tracked_inodes.push_back(kv.first);
        }
        NexFS::file_io_stats_lock.unlock_shared();
        for (int inode_id : all_tracked_inodes) {
            NexFS::finalize_lifetime_bandwidth(inode_id);
        }
        NexFS::dump_file_io_statistics(
            output_folder_str + "file_io_stats." + _config->workload_name +
            "." + _config->baseline_name + ".csv");
    }

    stringstream ss;
    ss << _config->gc_low_waterm << _config->gc_high_waterm;
    // string sub_str = ss.str();
    string sub_str = "";
    if (_config->exec_type == 0) {
        NexFS::dump_all_requests_to_file(output_folder_str + "dumpreq.dat." + _config->workload_name + "." + _config->baseline_name + sub_str);
        NexFS::dump_gcreq_and_backgroundreq_to_file(output_folder_str + "dumpgc.dat." + _config->workload_name + "." + _config->baseline_name + sub_str, output_folder_str + "dumpbg.dat." + _config->workload_name + "." + _config->baseline_name + sub_str);
        NexFS::dump_gc_times_to_file(output_folder_str + "gc_times.dat." + _config->workload_name + "." + _config->baseline_name + sub_str);
        NexFS::dump_all_gc_requests_to_file(output_folder_str + "allgc.dat." + _config->workload_name + "." + _config->baseline_name + sub_str);
        NexFS::dump_inode_mappings_to_file(output_folder_str + "inode2fileid.dat." + _config->workload_name + "." + _config->baseline_name + sub_str);
        NexFS::dump_gc_log_info_to_file(output_folder_str + "gc_log_info.dat." + _config->workload_name + "." + _config->baseline_name + sub_str);
    } else {
        NexFS::dump_all_requests_to_file(output_folder_str + "dumpreq.dat." + _config->workload_name + "." + _config->workload_name_bw + "." + _config->baseline_name  + sub_str);
        NexFS::dump_gcreq_and_backgroundreq_to_file(output_folder_str + "dumpgc.dat." + _config->workload_name + "." + _config->workload_name_bw + "."  + _config->baseline_name  + sub_str, output_folder_str + "dumpbg.dat." + _config->workload_name + "." + _config->workload_name_bw + "." + _config->baseline_name  + sub_str);
        NexFS::dump_gc_times_to_file(output_folder_str + "gc_times.dat." + _config->workload_name + "." + _config->workload_name_bw + "." + _config->baseline_name + sub_str);
        NexFS::dump_all_gc_requests_to_file(output_folder_str + "allgc.dat." + _config->workload_name + "." + _config->workload_name_bw + "." + _config->baseline_name + sub_str);
        NexFS::dump_inode_mappings_to_file(output_folder_str + "inode2fileid.dat." + _config->workload_name + "." + _config->workload_name_bw + "." + _config->baseline_name + sub_str);
        NexFS::dump_gc_log_info_to_file(output_folder_str + "gc_log_info.dat." + _config->workload_name + "." + _config->workload_name_bw + "." + _config->baseline_name + sub_str);
    }
    NexFS::stop_lock.unlock();

    // Misprediction-handling threshold sweep: emit the counters as a single
    // grep-able JSON line before exit.
    if (_config->mispredict_enable) {
        NexFS::print_mispredict_summary();
    }

    // Background IO threads don't check stop_flag and block on queue dequeue,
    // so they can't be joined cleanly. All results are flushed to disk above,
    // so it's safe to exit immediately.
    printf("All results dumped. Exiting.\n");
    _exit(0);
}