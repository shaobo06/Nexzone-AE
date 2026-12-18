#ifndef IO_MONITOR_H
#define IO_MONITOR_H

using std::string;

const string ansi_clearline_str = "\033[2K\r";
const char *ansi_clearline = ansi_clearline_str.c_str();

const string ansi_clearscreen_str = "\033[2J\033[H";
const char *ansi_clearscreen = ansi_clearscreen_str.c_str();

const string ansi_reset_cursor_str = "\033[H";

#define CIRC_BUF_LEN 100

#include <nlohmann/json.hpp>
#include <algorithm>
#include <include/zone/zone.hpp>
#include <include/dentry.hpp>
#include <include/trace_io.hpp>

void get_ground_truth_prediction(std::string trace_load_file, std::unordered_map<std::string, std::vector<double>>& ground_truth_vectors);

namespace NexFS {
    off_t getCacheUsed();
    std::vector<int> get_clean_dirty_pages();
    void displayLogProfile(FILE* fd);
    std::vector<int> get_all_queue_sizes();
    class IOMonitor;

    class IOMonRequest {
        public:
            int inode_id;
            int iosize;
            int latency;
            int latency_posix2io;
            int latency_io;
            int latency_io2posix;       
            int rw;
    };

    zone::SafeQueue<IOMonRequest*> io_monitor_queue;

    class IOProfile {
        public:
            time_t start_time;
            time_t current_time;
            int circ_buf_len;
            int* circ_buf_timestamps;
            int* read_io_cnt;
            int* write_io_cnt;
            int* iosize_read;
            int* iosize_write;
            int* iolatency_read;
            int* iolatency_write;
            // detailed profiling
            int* posix2io_rlatency;
            int* io2io_rlatency;
            int* io2posix_rlatency;
            int* posix2io_wlatency;
            int* io2io_wlatency;
            int* io2posix_wlatency;
            int open_flag; // fs
            std::vector<int> lbas;
            double entrophy; // indirect val
            double rw_ratio; // indirect val
            int max_concurrent_io;
            int avg_open_time;
            int open_cnt;
            int close_cnt;
            int readahead_size;
            int fallocate_size;
            int fadvise_flags;
            int perc_sync_async;
            int fsync_time;
            int fstat_freq;
    };

    class IOPrediction {
    public:
        int read_bandwidth;
        int write_bandwidth;
        int priority;
        int size;
        int invalid_ratio;
    };

    void insertSorted(std::vector<long long>& vec, long long val) {
        auto it = std::lower_bound(vec.begin(), vec.end(), val);
        vec.insert(it, val);
    }

    void insertSorted(std::vector<double>& vec, double val) {
        auto it = std::lower_bound(vec.begin(), vec.end(), val);
        vec.insert(it, val);
    }

    class IOMonitor {
    private:
        // map from inode id to vector of profiling data
        std::unordered_map<int, NexFS::IOProfile*> profile_map;
        // map from zone id to vector of profiling data
        std::unordered_map<int, NexFS::IOProfile*> zone_profile_map;
        // std::mutex profile_map_mutex;
        // read/write lock
        NexFS::IOProfile device_profile;
        // total aggregated read bw
        double total_read_bytes;
        // total aggregated write vw
        double total_write_bytes;
        // fs read latency set
        std::vector<long long> fs_read_latency;
        // fs write latency set
        std::vector<long long> fs_write_latency;
        std::vector<long long> overall_latency;
        std::vector<double> per_sec_rbandwidth;
        std::vector<double> per_sec_wbandwidth;
        // fs read size set
        std::shared_timed_mutex device_profile_mutex;
        std::shared_timed_mutex profile_map_mutex;
        clock_t start_time;
        FILE* display_fd;
        // the per-inode lock is shared with the INodeMap, so we do not have it here.
        // ground truth prediction for each file
        std::shared_timed_mutex prediction_map_mutex;
        std::unordered_map<std::string, std::vector<double>> prediction_map;
        std::unordered_map<int, std::string> inode_path_map;

    public:
        void load_prediction(std::string filename) {
            // the prediction have a json format filename : [[filename1, filename2], [avg_read_bw1, ...], [avg_write_bw,...], [size1, ...], [invalid_ratio1, ...]]
            printf("Loading prediction from %s\n", filename.c_str());
            get_ground_truth_prediction(filename, prediction_map);
            printf("Loaded Prediction map size: %d\n", prediction_map.size());
            // std::ifstream ifs(filename);
            // nlohmann::json j = nlohmann::json::parse(ifs);
            // for (int i = 0; i < j[0].size(); i++) {
            //     NexFS::IOPrediction* prediction = new NexFS::IOPrediction();
            //     prediction->read_bandwidth = j[1][i];
            //     prediction->write_bandwidth = j[2][i];
            //     prediction->size = j[4][i];
            //     prediction->invalid_ratio = j[3][i];
            //     prediction_map[j[0][i]] = prediction;
            // }


        };
        void update_inode_mapping(int inode_id, std::string path) {
            prediction_map_mutex.lock();
            inode_path_map[inode_id] = path;
            prediction_map_mutex.unlock();
        };
        // get prediction from inode
        void get_prediction(int inode_id, std::vector<double>& _prediction) {
            prediction_map_mutex.lock_shared();
            auto path_it = inode_path_map.find(inode_id);
            if (path_it == inode_path_map.end()) {
                prediction_map_mutex.unlock_shared();
                return;
            }
            auto pred_it = prediction_map.find(path_it->second);
            if (pred_it == prediction_map.end()) {
                prediction_map_mutex.unlock_shared();
                return;
            }
            std::vector<double> prediction = pred_it->second;
            prediction_map_mutex.unlock_shared();
            _prediction = prediction;
        };
        IOMonitor(std::string display_filename) { 
            display_fd = fopen(display_filename.c_str(), "w");
            // initialize device profile
            device_profile.start_time = time(NULL);
            device_profile.current_time = time(NULL);
            device_profile.circ_buf_len = CIRC_BUF_LEN;
            device_profile.circ_buf_timestamps = new int[CIRC_BUF_LEN];
            device_profile.read_io_cnt = new int[CIRC_BUF_LEN];
            device_profile.write_io_cnt = new int[CIRC_BUF_LEN];
            device_profile.iosize_read = new int[CIRC_BUF_LEN];
            device_profile.iosize_write = new int[CIRC_BUF_LEN];
            device_profile.iolatency_read = new int[CIRC_BUF_LEN];
            device_profile.iolatency_write = new int[CIRC_BUF_LEN];
            device_profile.posix2io_rlatency = new int[CIRC_BUF_LEN];
            device_profile.io2io_rlatency = new int[CIRC_BUF_LEN];
            device_profile.io2posix_rlatency = new int[CIRC_BUF_LEN];
            device_profile.posix2io_wlatency = new int[CIRC_BUF_LEN];
            device_profile.io2io_wlatency = new int[CIRC_BUF_LEN];
            device_profile.io2posix_wlatency = new int[CIRC_BUF_LEN];
            for (int i = 0; i < CIRC_BUF_LEN; i++) {
                device_profile.circ_buf_timestamps[i] = 0;
                device_profile.read_io_cnt[i] = 0;
                device_profile.write_io_cnt[i] = 0;
                device_profile.iosize_read[i] = 0;
                device_profile.iosize_write[i] = 0;
                device_profile.iolatency_read[i] = 0;
                device_profile.iolatency_write[i] = 0;
                device_profile.posix2io_rlatency[i] = 0;
                device_profile.io2io_rlatency[i] = 0;
                device_profile.io2posix_rlatency[i] = 0;
                device_profile.posix2io_wlatency[i] = 0;
                device_profile.io2io_wlatency[i] = 0;
                device_profile.io2posix_wlatency[i] = 0;
            }
            device_profile.open_flag = 0;
            device_profile.entrophy = 0;
            device_profile.rw_ratio = 0;
            device_profile.max_concurrent_io = 0;
            device_profile.avg_open_time = 0;
            device_profile.readahead_size = 0;
            device_profile.fallocate_size = 0;
            device_profile.fadvise_flags = 0;
            device_profile.perc_sync_async = 0;
            device_profile.fsync_time = 0;
            device_profile.fstat_freq = 0;
        };
        ~IOMonitor() {};
        void check_and_create_profile(int inode_id) {
            profile_map_mutex.lock();
            if (profile_map.find(inode_id) == profile_map.end()) {
                IOProfile* profile = new IOProfile();
                profile->start_time = time(NULL);
                profile->current_time = time(NULL);
                profile->circ_buf_len = CIRC_BUF_LEN;
                profile->circ_buf_timestamps = new int[CIRC_BUF_LEN];
                profile->read_io_cnt = new int[CIRC_BUF_LEN];
                profile->write_io_cnt = new int[CIRC_BUF_LEN];
                profile->iosize_read = new int[CIRC_BUF_LEN];
                profile->iosize_write = new int[CIRC_BUF_LEN];
                profile->iolatency_read = new int[CIRC_BUF_LEN];
                profile->iolatency_write = new int[CIRC_BUF_LEN];
                profile->posix2io_rlatency = new int[CIRC_BUF_LEN];
                profile->io2io_rlatency = new int[CIRC_BUF_LEN];
                profile->io2posix_rlatency = new int[CIRC_BUF_LEN];
                profile->posix2io_wlatency = new int[CIRC_BUF_LEN];
                profile->io2io_wlatency = new int[CIRC_BUF_LEN];
                profile->io2posix_wlatency = new int[CIRC_BUF_LEN];
                for (int i = 0; i < CIRC_BUF_LEN; i++) {
                    profile->circ_buf_timestamps[i] = 0;
                    profile->read_io_cnt[i] = 0;
                    profile->write_io_cnt[i] = 0;
                    profile->iosize_read[i] = 0;
                    profile->iosize_write[i] = 0;
                    profile->iolatency_read[i] = 0;
                    profile->iolatency_write[i] = 0;
                    profile->posix2io_rlatency[i] = 0;
                    profile->io2io_rlatency[i] = 0;
                    profile->io2posix_rlatency[i] = 0;
                    profile->posix2io_wlatency[i] = 0;
                    profile->io2io_wlatency[i] = 0;
                    profile->io2posix_wlatency[i] = 0;
                }
                profile->open_flag = 0;
                profile->entrophy = 0;
                profile->rw_ratio = 0;
                profile->max_concurrent_io = 0;
                profile->avg_open_time = 0;
                profile->readahead_size = 0;
                profile->fallocate_size = 0;
                profile->fadvise_flags = 0;
                profile->perc_sync_async = 0;
                profile->fsync_time = 0;
                profile->fstat_freq = 0;
                profile_map[inode_id] = profile;
            };
            profile_map_mutex.unlock();
        };

        // for each data in IOProfile, create a function to update it
        void record_read_op_sync(int inode_id, int iosize, long long latency, long long latency_posix2io, long long latency_io, long long latency_io2posix) {
            check_and_create_profile(inode_id);
            time_t current_time = time(NULL);
            // update inode profile
            IOProfile* profile = profile_map[inode_id];
            int idx = (int(current_time) - int(profile->start_time)) % profile->circ_buf_len;
            if (int(current_time) - int(profile->current_time) > 1) {
                // update the circ_buf
                profile->circ_buf_timestamps[idx] = int(current_time);
                profile->read_io_cnt[idx] = 0;
                profile->write_io_cnt[idx] = 0;
                profile->iosize_read[idx] = 0;
                profile->iosize_write[idx] = 0;
                profile->iolatency_read[idx] = 0;
                profile->iolatency_write[idx] = 0;
                profile->posix2io_rlatency[idx] = 0;
                profile->io2io_rlatency[idx] = 0;
                profile->io2posix_rlatency[idx] = 0;
                profile->posix2io_wlatency[idx] = 0;
                profile->io2io_wlatency[idx] = 0;
                profile->io2posix_wlatency[idx] = 0;
                profile->current_time = current_time;
            }
            // update read cnt, read size
            profile->read_io_cnt[idx] += 1;
            profile->iosize_read[idx] += iosize;
            profile->iolatency_read[idx] += latency;
            profile->posix2io_rlatency[idx] += latency_posix2io;
            profile->io2io_rlatency[idx] += latency_io;
            profile->io2posix_rlatency[idx] += latency_io2posix;
            // update device profile
            device_profile_mutex.lock();
            idx = (int(current_time) - int(device_profile.start_time)) % device_profile.circ_buf_len;
            if (int(current_time) - int(device_profile.current_time) > 1) {
                // update the circ_buf
                device_profile.circ_buf_timestamps[idx] = int(current_time);
                device_profile.read_io_cnt[idx] = 0;
                device_profile.write_io_cnt[idx] = 0;
                device_profile.iosize_read[idx] = 0;
                device_profile.iosize_write[idx] = 0;
                device_profile.iolatency_read[idx] = 0;
                device_profile.iolatency_write[idx] = 0;
                device_profile.posix2io_rlatency[idx] = 0;
                device_profile.io2io_rlatency[idx] = 0;
                device_profile.io2posix_rlatency[idx] = 0;
                device_profile.posix2io_wlatency[idx] = 0;
                device_profile.io2io_wlatency[idx] = 0;
                device_profile.io2posix_wlatency[idx] = 0;
                device_profile.current_time = current_time;
            }
            // update read cnt, read size
            device_profile.read_io_cnt[idx] += 1;
            device_profile.iosize_read[idx] += iosize;
            device_profile.iolatency_read[idx] += latency;
            device_profile.posix2io_rlatency[idx] += latency_posix2io;
            device_profile.io2io_rlatency[idx] += latency_io;
            device_profile.io2posix_rlatency[idx] += latency_io2posix;
            device_profile.posix2io_wlatency[idx] += 0;
            device_profile.io2io_wlatency[idx] += 0;
            device_profile.io2posix_wlatency[idx] += 0;
            total_read_bytes += (double)iosize;
            // insertSorted(fs_read_latency, latency);
            // insertSorted(overall_latency, latency);
            // fs_read_latency.push_back(latency);
            // overall_latency.push_back(latency);
            device_profile_mutex.unlock();
        };
        void record_write_op_sync(int inode_id, int iosize, long long latency, long long latency_posix2io, long long latency_io, long long latency_io2posix) {
            // same as record_read_op
            check_and_create_profile(inode_id);
            time_t current_time = time(NULL);
            IOProfile* profile = profile_map[inode_id];
            int idx = (int(current_time) - int(profile->start_time)) % profile->circ_buf_len;
            if (int(current_time) - int(profile->current_time) > 1) {
                // update the circ_buf
                profile->circ_buf_timestamps[idx] = int(current_time);
                profile->read_io_cnt[idx] = 0;
                profile->write_io_cnt[idx] = 0;
                profile->iosize_read[idx] = 0;
                profile->iosize_write[idx] = 0;
                profile->iolatency_read[idx] = 0;
                profile->iolatency_write[idx] = 0;
                profile->posix2io_rlatency[idx] = 0;
                profile->io2io_rlatency[idx] = 0;
                profile->io2posix_rlatency[idx] = 0;
                profile->posix2io_wlatency[idx] = 0;
                profile->io2io_wlatency[idx] = 0;
                profile->io2posix_wlatency[idx] = 0;
                profile->current_time = current_time;
            }
            // update write cnt, write size
            profile->write_io_cnt[idx] += 1;
            profile->iosize_write[idx] += iosize;
            profile->iolatency_write[idx] += latency;
            // update device profile
            device_profile_mutex.lock();
            idx = (int(current_time) - int(device_profile.start_time)) % device_profile.circ_buf_len;
            if (int(current_time) - int(device_profile.current_time) > 1) {
                // update the circ_buf
                device_profile.circ_buf_timestamps[idx] = int(current_time);
                device_profile.read_io_cnt[idx] = 0;
                device_profile.write_io_cnt[idx] = 0;
                device_profile.iosize_read[idx] = 0;
                device_profile.iosize_write[idx] = 0;
                device_profile.iolatency_read[idx] = 0;
                device_profile.iolatency_write[idx] = 0;
                device_profile.posix2io_rlatency[idx] = 0;
                device_profile.io2io_rlatency[idx] = 0;
                device_profile.io2posix_rlatency[idx] = 0;
                device_profile.posix2io_wlatency[idx] = 0;
                device_profile.io2io_wlatency[idx] = 0;
                device_profile.io2posix_wlatency[idx] = 0;
                device_profile.current_time = current_time;
            }
            // update write cnt, write size
            device_profile.write_io_cnt[idx] += 1;
            device_profile.iosize_write[idx] += iosize;
            device_profile.iolatency_write[idx] += latency;
            device_profile.posix2io_rlatency[idx] += 0;
            device_profile.io2io_rlatency[idx] += 0;
            device_profile.io2posix_rlatency[idx] += 0;
            device_profile.posix2io_wlatency[idx] += latency_posix2io;
            device_profile.io2io_wlatency[idx] += latency_io;
            device_profile.io2posix_wlatency[idx] += latency_io2posix;
            total_write_bytes += (double) iosize;
            // fs_write_latency.push_back(latency);
            // overall_latency.push_back(latency);
            // insertSorted(fs_write_latency, latency);
            // insertSorted(overall_latency, latency);
            device_profile_mutex.unlock();
        };

        void record_read_op_async(int inode_id, int iosize, long long latency, long long latency_posix2io, long long latency_io, long long latency_io2posix) {
            // push it to the queue
            IOMonRequest* req = new IOMonRequest();
            req->inode_id = inode_id;
            req->iosize = iosize;
            req->latency = latency;
            req->latency_posix2io = latency_posix2io;
            req->latency_io = latency_io;
            req->latency_io2posix = latency_io2posix;
            req->rw = 0;
            io_monitor_queue.enqueue(req);
        };

        void record_write_op_async(int inode_id, int iosize, long long latency, long long latency_posix2io, long long latency_io, long long latency_io2posix) {
            // push it to the queue
            IOMonRequest* req = new IOMonRequest();
            req->inode_id = inode_id;
            req->iosize = iosize;
            req->latency = latency;
            req->latency_posix2io = latency_posix2io;
            req->latency_io = latency_io;
            req->latency_io2posix = latency_io2posix;
            req->rw = 1;
            io_monitor_queue.enqueue(req);
        };

        void deque_and_update() {
            IOMonRequest* req = io_monitor_queue.dequeue();
            if (req->rw == 0) {
                record_read_op_sync(req->inode_id, req->iosize, req->latency, req->latency_posix2io, req->latency_io, req->latency_io2posix);
            } else {
                record_write_op_sync(req->inode_id, req->iosize, req->latency, req->latency_posix2io, req->latency_io, req->latency_io2posix);
            }
        };


        void display() {
            if (!display_fd) {
                return;
            }
            // display the profiling data
            // average read/write iops and average read/write size
            int read_iops = 0, write_iops = 0, iosize_read = 0, iosize_write = 0;
            double iolatency_read = 0, iolatency_write = 0;
            double pos2io_rlatency = 0, io2io_rlatency = 0, io2pos_rlatency = 0;
            double pos2io_wlatency = 0, io2io_wlatency = 0, io2pos_wlatency = 0;
            // int cnt = 0;
            device_profile_mutex.lock();
            // just display the latest data
            int idx = (int(device_profile.current_time + device_profile.circ_buf_len - 1) - int(device_profile.start_time)) % device_profile.circ_buf_len;
            read_iops = device_profile.read_io_cnt[idx];
            write_iops = device_profile.write_io_cnt[idx];
            if (read_iops != 0) {
                iosize_read = device_profile.iosize_read[idx] / read_iops;
                iolatency_read = (double)device_profile.iolatency_read[idx] / read_iops;
                pos2io_rlatency = (double)device_profile.posix2io_rlatency[idx] / read_iops;
                io2io_rlatency = (double)device_profile.io2io_rlatency[idx] / read_iops;
                io2pos_rlatency = (double)device_profile.io2posix_rlatency[idx] / read_iops;
            }
            if (write_iops != 0) {
                iosize_write = device_profile.iosize_write[idx] / write_iops;
                iolatency_write = device_profile.iolatency_write[idx] / write_iops;
                pos2io_wlatency = (double)device_profile.posix2io_wlatency[idx] / write_iops;
                io2io_wlatency = (double)device_profile.io2io_wlatency[idx] / write_iops;
                io2pos_wlatency = (double)device_profile.io2posix_wlatency[idx] / write_iops;
            }
            double average_read_latency = 0, average_write_latency = 0;
            double p99_read_latency = 0, p99_write_latency = 0, p99_overall_latency = 0;
            double p999_read_latency = 0, p999_write_latency = 0, p999_overall_latency = 0;
            double p9999_read_latency = 0, p9999_write_latency = 0, p9999_overall_latency = 0;
            // if (fs_read_latency.size() != 0) {
            //     // std::sort(fs_read_latency.begin(), fs_read_latency.end());
            //     p99_read_latency = (double) fs_read_latency[(int) (fs_read_latency.size() * 99.0 / 100)];
            //     p999_read_latency = (double) fs_read_latency[(int) (fs_read_latency.size() * 99.9 / 100)];
            //     p9999_read_latency = (double) fs_read_latency[(int) (fs_read_latency.size() * 99.99 / 100)];
            // }
            // if (fs_write_latency.size() != 0) {
            //     // std::sort(fs_write_latency.begin(), fs_write_latency.end());
            //     p99_write_latency = (double) fs_write_latency[(int) (fs_write_latency.size() * 99.0 / 100)];
            //     p999_write_latency = (double) fs_write_latency[(int) (fs_write_latency.size() * 99.9 / 100)];
            //     p9999_write_latency = (double) fs_write_latency[(int) (fs_write_latency.size() * 99.99 / 100)];
            //     // fprintf(display_fd, "DEBUG: Write Latency NUM %d, P99 index %d, P99 value %f\n", fs_write_latency.size(), (int) (fs_write_latency.size() * 99.0 / 100), p99_write_latency);
            //     // sample some data in fs_write_latency
            //     // for (int i = 0; i < fs_write_latency.size(); i++) {
            //     //     fprintf(display_fd, "DEBUG: Write Latency %d %d\n", i, fs_write_latency[i]);
            //     // }
            // }
            // // join sort the read and write latency
            // // std::vector<long long> overall_latency;
            // // overall_latency.insert(overall_latency.end(), fs_read_latency.begin(), fs_read_latency.end());
            // // overall_latency.insert(overall_latency.end(), fs_write_latency.begin(), fs_write_latency.end());
            // if (overall_latency.size() != 0) {
            //     // std::sort(overall_latency.begin(), overall_latency.end());
            //     p99_overall_latency = (double) overall_latency[(int) (overall_latency.size() * 99.0 / 100)];
            //     p999_overall_latency = (double) overall_latency[(int) (overall_latency.size() * 99.9 / 100)];
            //     p9999_overall_latency = (double) overall_latency[(int) (overall_latency.size() * 99.99 / 100)];
            // }
            // double total_read_bw = (double)total_read_bytes / 1024 / 1024  / (device_profile.current_time - device_profile.start_time);
            // double total_write_bw = (double)total_write_bytes / 1024 / 1024 / (device_profile.current_time - device_profile.start_time);
            
            device_profile_mutex.unlock();
            // if (cnt != 0) {
            //     read_iops /= cnt;
            //     write_iops /= cnt;
            //     iosize_read /= cnt;
            //     iosize_write /= cnt;
            //     iolatency_read /= cnt;
            //     iolatency_write /= cnt;
            // }
            double write_bw = (double)16 * (double)write_iops / 1024;
            double read_bw = (double)16 * (double)read_iops / 1024;
            per_sec_rbandwidth.push_back(read_bw);
            per_sec_wbandwidth.push_back(write_bw);
            double total_read_bw = 0;
            double total_write_bw = 0;
            for (int i = 0; i < per_sec_rbandwidth.size(); i++) {
                total_read_bw += per_sec_rbandwidth[i];
            }
            for (int i = 0; i < per_sec_wbandwidth.size(); i++) {
                total_write_bw += per_sec_wbandwidth[i];
            }
            // display the device profile
            total_read_bw = total_read_bw / per_sec_rbandwidth.size();
            total_write_bw = total_write_bw / per_sec_wbandwidth.size();
            
            // clear the screen
            fprintf(display_fd, ansi_clearscreen);
            // display the device profile
            fprintf(display_fd, "Device Profile:\n");
            fprintf(display_fd, "IO Monitor queue size %d\n", io_monitor_queue.size());
            fprintf(display_fd, "CURRENT PERF in 1s: READ BW: %.1f, WRITE BW: %.1f, Read Latency: %.1f, Write Latency: %.1f\n"
                    "POS2IO READ: %.1f, IO2IO READ: %.1f, IO2POS READ: %.1f\n"
                    "POS2IO WRITE: %.1f, IO2IO WRITE: %.1f, IO2POS WRITE: %.1f\n", read_bw, write_bw,
                    iolatency_read, iolatency_write, pos2io_rlatency, io2io_rlatency, io2pos_rlatency,
                    pos2io_wlatency, io2io_wlatency, io2pos_wlatency);
            fprintf(display_fd, "TOTAL: READ BW: %.1f, WRITE BW: %.1f,  Read Latency: %.1f, Write Latency: %.1f, \n"
                    "BREAKDOWN: \n"
                    "P99 Read: %.1f, P99 Write: %.1f, P99 Overall: %.1f, \n"
                    "P999 Read: %.1f, P999 Write: %.1f, P999 Overall: %.1f, \n"
                    "P9999 Read: %.1f, P9999 Write: %.1f, P9999 Overall: %.1f, \n"
                    "READ: %.1f, WRITE: %.1f\n", total_read_bw, total_write_bw, 
                    average_read_latency, average_write_latency, 
                    p99_read_latency, p99_write_latency, p99_overall_latency, 
                    p999_read_latency, p999_write_latency, p999_overall_latency, 
                    p9999_read_latency, p9999_write_latency, p9999_overall_latency, 
                    total_read_bytes, total_write_bytes);
            
            //print display queue size
            // fprintf(display)

            off_t cache_used = NexFS::getCacheUsed();
            std::vector<int> clean_dirty_pages = NexFS::get_clean_dirty_pages();
            fprintf(display_fd, "Cache used: %ld\n", cache_used);
            fprintf(display_fd, "Clean pages: %d, Dirty pages: %d, Reclaimed Pages %d\n", clean_dirty_pages[0], clean_dirty_pages[1], clean_dirty_pages[2]);
            displayLogProfile(display_fd);
            // display the queue info
            std::vector<int> queue_sizes = get_all_queue_sizes();
            // get_all_queue_sizes();
            // sizes.push_back(io_queue.size());
            // sizes.push_back(posix_queue.size());
            // sizes.push_back(read_completion_queue.size());
            // sizes.push_back(write_completion_queue.size());
            // // get _ssd queue size
            // std::vector<int> ssd_sizes = _ssd->get_die_queue_size();
            // sizes.insert(sizes.end(), ssd_sizes.begin(), ssd_sizes.end());
            fprintf(display_fd, "Queue Sizes: ");
            // print the queue name
            fprintf(display_fd, "IO Queue: %d, POSIX Queue: %d, Read Completion Queue: %d, Write Completion Queue: %d, SSD Comp Queue Read %d, SSD Comp Queue Write %d\n", 
                    queue_sizes[0], queue_sizes[1], queue_sizes[2], queue_sizes[3], queue_sizes[4], queue_sizes[5]);
            // print the ssd queue size
            fprintf(display_fd, "SSD Queue Sizes: ");
            for (int i = 4; i < queue_sizes.size(); i++) {
                fprintf(display_fd, "(%d:) %d, ", i - 3, queue_sizes[i]);
            } 
            
        }
        void set_open_flag(int inode_id, int flag) {
            check_and_create_profile(inode_id);
            profile_map[inode_id]->open_flag = flag;
        };
        // void set_entrophy(int inode_id, double entrophy) {
        //     profile_map[inode_id]->entrophy = entrophy;
        // };
        void update_max_concurrent_io(int inode_id, int concurrent_io) {
            check_and_create_profile(inode_id);
            if (concurrent_io > profile_map[inode_id]->max_concurrent_io) {
                profile_map[inode_id]->max_concurrent_io = concurrent_io;
            }
        };

        void open_cnt(int inode_id) {
            check_and_create_profile(inode_id);
            profile_map[inode_id]->open_cnt += 1;
        };

        void update_avg_open_time(int inode_id, int open_time) {
            check_and_create_profile(inode_id);
            profile_map[inode_id]->avg_open_time += open_time;
            profile_map[inode_id]->close_cnt += 1;
        };

        void set_readahead_size(int inode_id, int size) {
            check_and_create_profile(inode_id);
            profile_map[inode_id]->readahead_size = size;
        };

        void set_fallocate_size(int inode_id, int size) {
            check_and_create_profile(inode_id);
            profile_map[inode_id]->fallocate_size = size;
        };

        void set_fadvise_flags(int inode_id, int flags) {
            check_and_create_profile(inode_id);
            profile_map[inode_id]->fadvise_flags = flags;
        };
        
        // IOPrediction getPrediction(int inode_id) {
        //     check_and_create_profile(inode_id);
        //     // FixMe: we need to implement an prediction algorithm
        //     // return *(profile_map[inode_id]);
        // };
    };
}
#endif