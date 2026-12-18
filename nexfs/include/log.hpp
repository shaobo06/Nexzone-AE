#ifndef LOG_H
#define LOG_H

// #include <include/storagedevice.h>
#include <atomic>
#include <vector>
#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h> // For close, lseek, pread, pwrite
#include <stdexcept> // For std::runtime_error
#include <cstring>   // For strerror
#include <cerrno>    // For errno
#include <cstdlib>
#include <iostream>
#include <string>
#include <include/zone/zone.hpp>
#include <include/bitmap.hpp>
#include <include/inode.hpp>
#include <atomic>
#include <include/experiment_config.hpp>
#include <include/file_io_stats.hpp>
// #include <bitset>

#define TOTAL_NUM_CHANNEL 16
#define TOTAL_NUM_DIE 4
#define TOTAL_NUM_PLANE 1
#define TOTAL_NUM_BLOCK 900
#define MAX_ZONES 16
#define ZONE_PAGE_SIZE 16384
#define LOGMETA_CIRC_BUFFER_SIZE 100 

#define SMALL_ZONE_CHL 1
#define SMALL_ZONE_DIE 1
#define SMALL_ZONE_PLANE 1
#define SMALL_ZONE_BLOCK 64
#define LARGE_ZONE_CHL 2
#define LARGE_ZONE_DIE 2
#define LARGE_ZONE_PLANE 1
#define LARGE_ZONE_BLOCK 68
#define eZNS_LARGE_ZONE_CHL 4
#define eZNS_LARGE_ZONE_DIE 4
#define eZNS_LARGE_ZONE_PLANE 1
#define eZNS_LARGE_ZONE_BLOCK 34
#define eZNS_ONLINE_READ_LARGE_ZONE_BLOCK 34

// Collocation-only (exec_type == 1). Canonical single-workload eZNS no longer
// uses these constants; they remain because allocate_round_robin_large_eZNS_zone
// and allocate_round_robin_large_learning_zone still reference them on the
// collocation path, which is out of scope for the canonical eZNS rework.
#define eZNS_LARGE_ZONE_NOMG_CHL 2
#define eZNS_LARGE_ZONEE_NOMG_DIE 2
#define eZNS_LARGE_ZONEE_NOMG1_DIE 4

#define LEARNING_LARGE_ZONE_CHL 4
#define LEARNING_LARGE_ZONE_DIE 4
#define LEARNING_LARGE_ZONE_PLANE 1
#define LEARNING_LARGE_ZONE_BLOCK 17

#define LEARNING_FINE_GRANED_BLOCK 1
#define LEARNING_MAX_BLOCK_SIZE 16

inline double eZNS_LATENCY_THRESHOLD = 1000.0;
inline int eZNS_CONGESTION_WINDOW_SIZE = 64;

inline int RECLAIM_GRANULARITY = LARGE_ZONE_CHL * LARGE_ZONE_DIE * LARGE_ZONE_PLANE * LARGE_ZONE_BLOCK * PAGES_PER_BLK;

// using namespace zone;

namespace NexFS {
    long long public_get_current_time_microseconds();
    void setInodeCategory(int inodeid, int category);
    int getInodeCategory(int inodeid);
    void dump_all_requests_to_file(std::string filename);
    void dump_gcreq_and_backgroundreq_to_file(std::string filename_gcreq, std::string filename_bgreq);
    void dump_inode_mappings_to_file(std::string filename);
    void dump_zone_channel_mappings_to_file(std::string filename);
    void dump_gc_writepage_metadata_to_file(std::string filename);

    // GC Write Page Metadata - tracks GC page copies separately from application requests
    struct GCWritePageMeta {
        VirtAddress va;              // Virtual address being written
        long long time_issued;       // Time when writePage was called
        long long time_completed;    // Time when writePage returned
        int source_logid;            // Log ID the page was copied from (victim log)
    };
    std::vector<GCWritePageMeta> gc_writepage_metadata;
    std::mutex gc_writepage_metadata_lock;

    // GC Log Info - tracks info about each log when it's GCed
    struct GCLogInfo {
        int log_id;                  // Log ID
        double valid_page_ratio;     // Ratio of valid pages at GC time
        int valid_page_count;        // Number of valid pages copied
        int total_blocks_erased;     // Total blocks erased from this log
        int total_capacity;          // Total capacity of the log (in pages)
        long long gc_start_time;     // GC start time (microseconds)
        long long gc_end_time;       // GC end time (microseconds)
    };
    std::vector<GCLogInfo> gc_log_info;
    std::mutex gc_log_info_lock;

    // Helper function to record GC write page metadata
    inline void recordGCWritePage(VirtAddress va, int source_logid, long long start_time, long long end_time) {
        std::lock_guard<std::mutex> lock(gc_writepage_metadata_lock);
        GCWritePageMeta meta;
        meta.va = va;
        meta.source_logid = source_logid;
        meta.time_issued = start_time;
        meta.time_completed = end_time;
        gc_writepage_metadata.push_back(meta);
    }

    // Helper function to record GC log info
    inline void recordGCLogInfo(int log_id, double valid_page_ratio, int valid_page_count,
                                 int total_blocks_erased, int total_capacity,
                                 long long gc_start_time, long long gc_end_time) {
        std::lock_guard<std::mutex> lock(gc_log_info_lock);
        GCLogInfo info;
        info.log_id = log_id;
        info.valid_page_ratio = valid_page_ratio;
        info.valid_page_count = valid_page_count;
        info.total_blocks_erased = total_blocks_erased;
        info.total_capacity = total_capacity;
        info.gc_start_time = gc_start_time;
        info.gc_end_time = gc_end_time;
        gc_log_info.push_back(info);
    }

    // Global tracking for zone-to-channel mappings
    std::vector<std::tuple<int, std::vector<int>>> zone_channel_mappings;  // (logID, channel_ids)
    std::mutex zone_channel_mapping_lock;

    // Forward declarations for channel bandwidth tracking functions (defined in allocationscheme.hpp)
    std::vector<int> select_least_loaded_channels(int num_channels);
    void update_channel_bandwidth(const std::vector<int>& channel_ids, double bandwidth_delta);

    // static functions to allocate memory aligned buffer
    void* allocateAlignedBuffer(off_t size);
    void freeAlignedBuffer(void* buffer);
    // a wrapper for _cache->writepage
    void writePage(VirtAddress va, char* buffer, bool is_gc = false);
    bool pageExist(VirtAddress va);
    std::shared_timed_mutex logCreateLock;
    struct LogMeta {
        // moving average of the read/write bandwidth
        // these are profiling metadata
        time_t start_time;
        time_t current_checkpoint_time;
        // circular buffer for read/write bandwidth
        int profile_readbw[CIRC_BUFFER_SIZE];
        int profile_writebw[CIRC_BUFFER_SIZE];
        unsigned long long total_read;
        unsigned long long total_write;
        std::vector<int> write_latencies;
        std::vector<int> read_latencies;
        // the invalid ratio of the log
        int valid_pages;
        int invalid_pages;
        int unallocated_pages;
        double profile_invalid_ratio;
        // these are static metadata
        int logid;
        // the calculated maximum log_bw
        int log_bw;
        // the software priority set by user
        int log_priority;
        // the maximum size of the log
        int log_size;
        // the PREDICTED invalid ratio of the log
        double log_invalid_ratio;
        // the ACTUAL invalid bits in the log
        NexFS::BitMap* log_bitmap;
        // reverse mapping from the PhyAddress to the Inode, this is only for GC
        std::unordered_map<PhyAddress, VirtAddress> log_reverse_mapping;
    };

    bool isinUnlinked(int fd);
    
    std::vector<int> gc_reclaimed_log_size;
    std::vector<double> gc_time;

    class Log {
    public:
        Log();
        Log(SSD* ssd, Zone* zone);
        Log(SSD* ssd, Zone* zone, bool reverse, int start_chl);
        ~Log();

        // append the new data to the log and return the offset
        // the size should be aligned to the block size ()
        int appendtoLog(char* buffer, int size, int uid);
        // this need to be thread safe
        // read the data from the log
        bool readfromLog(char* buffer, int size, int offset, int uid, bool regenerated);
        // get the free size of the log
        int getFreeSize() {
            return logSize * ZONE_PAGE_SIZE - logOffset.load();
        }
        int getWrittenPages() {
            return logOffset.load() / ZONE_PAGE_SIZE;
        }
        // allocate a new data chunk from the log
        bool allocateFromLog(int size) {
            // TODO whether it is being GCed
            assert(size % ZONE_PAGE_SIZE == 0);
            gcLock.lock_shared();
            if (isGCed || isPageCopied) {
                gcLock.unlock_shared();
                return false;
            }
            gcLock.unlock_shared();
            off_t curOffset = logOffset.fetch_add(static_cast<off_t>(size));
            if (curOffset  >= logSize * ZONE_PAGE_SIZE) {
                // printf("Log current full offset %u, logsize %u.\n", curOffset, logSize * ZONE_PAGE_SIZE);
                logOffset.fetch_sub(static_cast<off_t>(size));
                return false;
            }
            return true;
        }
        // this is for the eZNS baseline
        std::shared_timed_mutex congestionLock;
        std::atomic<int> read_congestion_window_size;
        std::atomic<int> all_on_the_fly_requests;
        std::atomic<int> on_the_fly_requests;
        // Per-zone write queue depth. Used by canonical eZNS to detect write-burst
        // contention and decide whether to promote an inode to a fat aux zone.
        std::atomic<int> write_on_the_fly_requests;
        // we should monitor the bandwidth of the log inside the log function
        LogMeta logMeta;
        // add a lock for logMeta
        std::mutex logMetaLock;
        // GC lock
        std::shared_timed_mutex gcLock;
        bool isGCed;
        bool isPageCopied;
        int prio;
        time_t creation_time;
        time_t destroy_time;
        // lock for updating the logMeta
        void read_request_profile(int size, int latency) {
            std::lock_guard<std::mutex> lock(logMetaLock);
            time_t cur_time = time(nullptr);
            if (cur_time - logMeta.current_checkpoint_time >= 1) {
                logMeta.current_checkpoint_time = cur_time;
                logMeta.profile_readbw[logMeta.current_checkpoint_time % CIRC_BUFFER_SIZE] = 0;
            }
            logMeta.profile_readbw[logMeta.current_checkpoint_time % CIRC_BUFFER_SIZE] += size;
            logMeta.total_read += (unsigned long long)size;
            // logMeta.read_latencies.push_back(latency);
        }
        void write_request_profile(int size, int latency, int offset) {
            std::lock_guard<std::mutex> lock(logMetaLock);
            time_t cur_time = time(nullptr);
            if (cur_time - logMeta.current_checkpoint_time >= 1) {
                logMeta.current_checkpoint_time = cur_time;
                logMeta.profile_writebw[logMeta.current_checkpoint_time % CIRC_BUFFER_SIZE] = 0;
            }
            logMeta.profile_writebw[logMeta.current_checkpoint_time % CIRC_BUFFER_SIZE] += size;
            // logMeta.write_latencies.push_back(latency);
            logMeta.total_write += (unsigned long long)size;
            int num_writes = size / ZONE_PAGE_SIZE;
            assert(num_writes == 1);
            for (int i = 0; i < num_writes; i++) {
                tprintf("Log %d setting bit %d\n", logMeta.logid, (offset + i));
                logMeta.log_bitmap->set_bit((offset + i));
                assert(logMeta.log_bitmap->test_bit((offset + i)));
                logMeta.valid_pages++;
                logMeta.unallocated_pages--;
            }
        }
        // Phase 1d: when from_overwrite=true the invalidation is caused by a
        // new write to the same logical offset (the previous block on flash
        // becomes garbage). When from_overwrite=false the invalidation came
        // from unlink-style cleanup so it must NOT be counted toward the
        // file's overwrite_ratio ML target.
        void make_invalid(int offset, bool from_overwrite = true) {
            if (isGCed) {
                return;
            }
            std::lock_guard<std::mutex> lock(logMetaLock);
            tprintf("Log %d clearing bit %d\n", logMeta.logid, offset);
            if (!logMeta.log_bitmap->test_bit((offset))) {
                return;
            }
            logMeta.log_bitmap->clear_bit(offset);
            assert(false == logMeta.log_bitmap->test_bit((offset)));
            logMeta.invalid_pages++;
            logMeta.valid_pages--;
            if (from_overwrite) {
                auto it = logMeta.log_reverse_mapping.find({(unsigned int)logMeta.logid, (unsigned int)offset});
                if (it != logMeta.log_reverse_mapping.end()) {
                    update_file_stats_on_overwrite((int)it->second.inode);
                }
            }
        }

        void printProfile(FILE* fd) {
            std::lock_guard<std::mutex> lock(logMetaLock);
            // average read/wriet latency 
            double average_read_latency = 0, average_write_latency = 0;
            if (isGCed) {
                fprintf(fd, "Log %d (%s): R BW: %.1f, W BW: %.1f, Invalid: %.2f, R tot %llu, W tot %llu, tot size %llu\n", logMeta.logid, "Already GCed",
                (double)logMeta.profile_readbw[logMeta.current_checkpoint_time % CIRC_BUFFER_SIZE] / 1024 / 1024, 
                (double)logMeta.profile_writebw[logMeta.current_checkpoint_time % CIRC_BUFFER_SIZE] / 1024 / 1024, 
                (double) logMeta.invalid_pages / (logMeta.valid_pages + logMeta.invalid_pages + logMeta.unallocated_pages), logMeta.total_read, logMeta.total_write, logMeta.log_size);
            } else {
                fprintf(fd, "Log %d (%s): R BW: %.1f, W BW: %.1f, Invalid: %.2f, R Tot %llu, W tot %llu, size %llu, type %d\n", 
                logMeta.logid, "Active", 
                (double) (logMeta.profile_readbw[logMeta.current_checkpoint_time % CIRC_BUFFER_SIZE])/ 1024 / 1024, 
                (double) (logMeta.profile_writebw[logMeta.current_checkpoint_time % CIRC_BUFFER_SIZE]) / 1024 / 1024, 
                (double) logMeta.invalid_pages / (logMeta.valid_pages + logMeta.invalid_pages + logMeta.unallocated_pages), logMeta.total_read, logMeta.total_write, logMeta.log_size, prio);
            }
            
        }

        // asyncronous version, this should be used for all baselines.
        void reclaimLog_zns_plus(std::vector<int> &reqids, std::vector<VirtAddress> &addrs) {
            // 0. acquire the GC lock and block all read request to the zone
            // 1. read all the valid pages, and write to the page cache, put into page cache
            gcLock.lock();
            isPageCopied = true;
            gcLock.unlock();
            // add time measurement
            for (int i = 0; i < logSize; i++) {
                if (logMeta.log_bitmap->test_bit(i)) {
                    // read the data
                    // printf("Reading valid page %d from log %d\n", i, logMeta.logid);
                    char* buffer = static_cast<char*>(NexFS::allocateAlignedBuffer(ZONE_PAGE_SIZE));
                    // readfromLog(buffer, ZONE_PAGE_SIZE, i);
                    int uid = NexFS::get_global_req_id();
                    int reqid = _zone->read(buffer, i, true, uid);
                    // all_on_the_fly_requests.fetch_add(1);
                    reqids.push_back(reqid);
                    // // get the virtual address
                    VirtAddress va = logMeta.log_reverse_mapping[{logMeta.logid, i}];
                    // printf("Valid Page Read Submitted. VA %lu %lu\n", va.inode, va.offset);
                    // assert(!isinUnlinked((int)va.inode));
                    addrs.push_back(va);
                }
            }
            destroy_time = NexFS::public_get_current_time_microseconds();
        };

        int log_reclaim_offset = 0;

        void reclaimLog_partial(std::vector<int> &reqids, std::vector<VirtAddress> &addrs) {
            // 0. acquire the GC lock and block all read request to the zone
            // 1. read all the valid pages, and write to the page cache, put into page cache
            gcLock.lock();
            isPageCopied = true;
            gcLock.unlock();
            // add time measurement
            int thisstage = log_reclaim_offset / RECLAIM_GRANULARITY;
            for (int i = log_reclaim_offset; i < logSize; i++) {
                if (logMeta.log_bitmap->test_bit(i)) {
                    // read the data
                    // printf("Reading valid page %d from log %d\n", i, logMeta.logid);
                    char* buffer = static_cast<char*>(NexFS::allocateAlignedBuffer(ZONE_PAGE_SIZE));
                    // readfromLog(buffer, ZONE_PAGE_SIZE, i);
                    int uid = NexFS::get_global_req_id();
                    int reqid = _zone->read(buffer, i, true, uid);
                    // all_on_the_fly_requests.fetch_add(1);
                    reqids.push_back(reqid);
                    // // get the virtual address
                    VirtAddress va = logMeta.log_reverse_mapping[{logMeta.logid, i}];
                    // printf("Valid Page Read Submitted. VA %lu %lu\n", va.inode, va.offset);
                    // assert(!isinUnlinked((int)va.inode));
                    addrs.push_back(va);
                }
                log_reclaim_offset += 1;
                if (log_reclaim_offset % RECLAIM_GRANULARITY == 0) {
                    break;
                }
            }
            destroy_time = NexFS::public_get_current_time_microseconds();
            return;
        };

        void lockGC() {
            gcLock.lock();
            isGCed = true;
        };

        void unlockGC() {
            gcLock.unlock();
        };


        double get_invalid_ratio() {
            std::lock_guard<std::mutex> lock(logMetaLock);
            // return (double) logMeta.invalid_pages / (logMeta.valid_pages + logMeta.invalid_pages + logMeta.unallocated_pages);
            if (logMeta.valid_pages == 0 && logMeta.invalid_pages == 0) {
                return 1.0;
            } else {
                // we implement erase_up_until
                return (double) logMeta.invalid_pages / (logMeta.valid_pages + logMeta.invalid_pages);
            }
        };

        double get_unallocated_percentage() {
            std::lock_guard<std::mutex> lock(logMetaLock);
            return (double) logMeta.unallocated_pages / (logMeta.valid_pages + logMeta.invalid_pages + logMeta.unallocated_pages);
        }

        //TODO remove the hard-code here
        int get_num_blocks_written() {
            std::lock_guard<std::mutex> lock(logMetaLock);
            return (int) ( (double) (logMeta.valid_pages + logMeta.invalid_pages) ) / 256.0 + 1; // 256 is the page number per block
        }

        int get_potential_invalid_pages() {
            std::lock_guard<std::mutex> lock(logMetaLock);
            return logMeta.invalid_pages;
        };


        void reqCompleteLog() {
            all_on_the_fly_requests.fetch_sub(1);
        };

        // Canonical eZNS write queue depth hooks (Model C aux-zone promotion signal).
        void writeReqCompletedForLog() {
            write_on_the_fly_requests.fetch_sub(1);
        }
        int get_write_on_the_fly() {
            return write_on_the_fly_requests.load();
        }

        void readReqCompletedForLog(int latency) {
            // on_the_fly_requests.fetch_sub(1);
            congestionLock.lock();
            // update the congestion window size
            if (_config->baseline_name == "ezns") {
                if ((double) latency > eZNS_LATENCY_THRESHOLD) {
                    read_congestion_window_size = std::max(1, (int) (read_congestion_window_size * eZNS_LATENCY_THRESHOLD /     ( 2 * latency )) );
                } else {
                    if (read_congestion_window_size == 0) {
                        read_congestion_window_size = eZNS_CONGESTION_WINDOW_SIZE;
                    } else {
                        read_congestion_window_size = std::min(eZNS_CONGESTION_WINDOW_SIZE, read_congestion_window_size + 2 * on_the_fly_requests / read_congestion_window_size);
                    }   
                }
            }
            
            // reduce the on the fly requests
            on_the_fly_requests--;
            congestionLock.unlock();
        }

        void set_offset(int offset = -1) {
            if (offset == -1) {
                logOffset.store(logSize);
            } else {
                logOffset.store(offset);
            }
            // logOffset.store(offset);
        }

        // this is for NexZone
        double _expected_invalid_ratio;
        double _expected_bandwidth;
        // this one is for 
        double _expected_used_bandwidth;
        double expected_capacity;
        double _expected_used_capacity;

        void set_expected_capacity( double _cap ) {
            expected_capacity = _cap;
            _expected_used_capacity = 0;
        }


        void allocate_file_to_log( double expected_used_capacity, double expected_used_bandwidth ) {
            _expected_used_capacity += expected_used_capacity;
            _expected_used_bandwidth += expected_used_bandwidth;

            // Update per-channel bandwidth tracking
            std::vector<int> channel_ids = get_zone_channel_ids();
            update_channel_bandwidth(channel_ids, expected_used_bandwidth);
        };

        void set_expected_invalid_ratio(double expected_invalid_ratio) {
            // printf("Setting expected invalid ratio %.1f\n", _expected_invalid_ratio);
            _expected_invalid_ratio = expected_invalid_ratio;
        };

        void set_expected_bandwidth(double expected_bandwidth) {
            // printf("Setting expected bandwidth %.1f\n", expected_bandwidth);
            _expected_bandwidth = expected_bandwidth;
        };

        double get_available_capacity() {
            return expected_capacity - _expected_used_capacity;
        };

        double get_expected_invalid_ratio() {
            // printf("Getting expected invalid ratio %.1f\n", _expected_invalid_ratio);
            return _expected_invalid_ratio;
        };

        double get_expected_bandwidth() {
            return _expected_bandwidth - _expected_used_bandwidth;
        };

        int get_num_blocks() {
            return _zone->get_num_blocks();
        }

        Zone* get_zone(){
            return _zone;
        }

        /**
         * Get list of channel IDs used by this log's zone
         */
        std::vector<int> get_zone_channel_ids() {
            std::vector<int> channel_ids;
            if (_zone != nullptr) {
                channel_ids = _zone->get_channels();
            }
            return channel_ids;
        }

        /**
         * Add file bandwidth to zone's allocated bandwidth
         * Also updates per-channel bandwidth tracking
         */
        void add_file_bw_to_zone(double bandwidth) {
            _expected_used_bandwidth += bandwidth;

            // Update per-channel bandwidth
            std::vector<int> channel_ids = get_zone_channel_ids();
            update_channel_bandwidth(channel_ids, bandwidth);
        }

        /**
         * Remove file bandwidth from zone's allocated bandwidth
         * Also updates per-channel bandwidth tracking
         */
        void rm_file_bw_from_zone(double bandwidth) {
            _expected_used_bandwidth -= bandwidth;
            if (_expected_used_bandwidth < 0) _expected_used_bandwidth = 0;

            // Update per-channel bandwidth (negative to subtract)
            std::vector<int> channel_ids = get_zone_channel_ids();
            update_channel_bandwidth(channel_ids, -bandwidth);
        }

    private:
        // NexFS::StorageDevice* storageDevice;
        Zone* _zone;
        off_t logSize;
        std::atomic<off_t> logOffset;
        
    };

    // serve as a mapping from the log id to the log,
    // log should not be removed to keep the log id consistent
    extern std::vector<Log*> logs;


    std::vector<Log*>* getLogs() {
        return &logs;
    }

    // create a new log and return the log id
    // TODO: other ways to create logs, for example, given zone size
    int createLog(SSD* ssd, Zone* zone);
    int createLog(SSD* ssd, int chl, int die, int plane, int block, int prio);
    int createLog(SSD* ssd, int chl, int die, int plane, int block, int prio, bool reverse, int start_chl);
    int createLog_bw_aware(SSD* ssd, int num_channels, int die, int plane, int block, int prio);
    void setLogOffset(int logId, int offset);
    // append the data to the log with the log id
    int appendtoLog(int logId, char* buffer, int size, int uid);
    // read the data from the log with the log id
    bool readfromLog(int logId, char* buffer, int size, int offset, int uid, bool regenerated);
    bool checkLogGC(int logId);
    // get the free size of the log with the log id
    int getLogFreeSize(int logId);
    bool allocateFromLog(int logId, int size);
    // garbage collection on logId
    // int reclaimLog(int logId);
    void displayLogProfile(FILE* fd);

    // metadata for GC
    void updateLogProfile(int logId, int size, int latency, int offset, int rw);
    void markInvalid(int logId, int offset, bool from_overwrite);
    void updateReverseMapping(int logId, PhyAddress addr, VirtAddress va);
    
    // for eZNS
    void updateReadCompleteLog(int logId, int latency);
    void reqCompleteLog(int logId);
    void writeReqCompleteLog(int logId);

    // void persistInode(INode* inode, int logId);
    void background_gc_flush_thread();
    void background_gc_zns_plus_thread();
    // void background_gc_bio_thread();
    void time_count_thread();
    void give_partial_full_block_to_allocscheme(int logId);
    int select_victim_log();
    int select_victim_log_znsplus();
    int print_victim_log_znsplus();
    double absolute_free_space_ratio();

    void removeLog(int logId);

    // Get channel and die IDs for a given log and offset
    // Returns {-1, -1} if log is invalid or has no zone
    std::pair<int, int> getChannelDieForLogOffset(int logId, int offset);

    double FREE_BLK_GC_RATIO_HIGHWATERM = 0.3;
    double FREE_BLK_GC_RATIO_LOWWATERM = 0.2;
    int STOP_TIME = 600;
}



using namespace NexFS;
using namespace zone;

#define LOG_ERROR_MSG "LOG: ERROR: "
#define LOG_PRINT_ERROR(msg) cout << "\n" << LOG_ERROR_MSG << msg << ": " << strerror(errno) << endl;
// #define FREE_BLK_GC_RATIO_HIGHWATERM 0.3
// #define FREE_BLK_GC_RATIO_LOWWATERM 0.2



namespace NexFS {
    std::vector<Log*> logs;
}

void NexFS::time_count_thread() {
    int cnt = 0;
    while (1) {
        cnt++;
        if (cnt > STOP_TIME) {
            NexFS::stop_flag = true;
            return;
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}

bool NexFS::checkLogGC(int logId) {
    if (logId < 0 || ((unsigned int)logId >= logs.size()) || logs[logId] == nullptr) {
        LOG_PRINT_ERROR("Invalid log id in checkloggc:" << logId);
        return true;
    }
    return logs[logId]->isGCed;
}

void NexFS::removeLog(int logId) {
    if (logId < 0 || ((unsigned int)logId >= logs.size()) || logs[logId] == nullptr) {
        LOG_PRINT_ERROR("Invalid log id in removelog:" << logId);
        return;
    }

    // delete logs[logId];
    // logs[logId] = nullptr;

}

void NexFS::setLogOffset(int logId, int offset) {
    if (logId < 0 || ((unsigned int)logId >= logs.size()) || logs[logId] == nullptr) {
        LOG_PRINT_ERROR("Invalid log id in setlogoffset:" << logId);
        return;
    }
    logs[logId]->set_offset(offset);
}

// NexFS::writePage is defined in pagecache.hpp after LRUPageCache is fully defined

void NexFS::displayLogProfile(FILE* fd) {
    fprintf(fd, "Displaying Log Profile, total Log: %lu\n", logs.size());
    for (int i = 0; i < logs.size(); i++) {
        if (logs[i] == nullptr) {
            continue;
        }
        logs[i]->printProfile(fd);
        // fprintf(fd, "Log %d: Read BW: %d, Write BW: %d, Invalid Ratio: %.1f\n", i, logs[i]->logMeta.profile_readbw[logs[i]->logMeta.current_checkpoint_time % CIRC_BUFFER_SIZE], logs[i]->logMeta.profile_writebw[logs[i]->logMeta.current_checkpoint_time % CIRC_BUFFER_SIZE], logs[i]->get_invalid_ratio());
    }
}

void NexFS::dump_zone_channel_mappings_to_file(std::string filename) {
    FILE* fd = fopen(filename.c_str(), "w");
    if (fd == nullptr) {
        printf("ERROR: Could not open file %s for writing zone-channel mappings\n", filename.c_str());
        return;
    }

    zone_channel_mapping_lock.lock();
    fprintf(fd, "=== Zone-to-Channel Mappings ===\n");
    fprintf(fd, "Total Zones (Logs): %lu\n\n", zone_channel_mappings.size());

    for (const auto& mapping : zone_channel_mappings) {
        int log_id = std::get<0>(mapping);
        const std::vector<int>& channels = std::get<1>(mapping);

        fprintf(fd, "Log ID %d -> Channels: [", log_id);
        for (size_t i = 0; i < channels.size(); i++) {
            fprintf(fd, "%d", channels[i]);
            if (i < channels.size() - 1) fprintf(fd, ", ");
        }
        fprintf(fd, "]\n");
    }
    fprintf(fd, "================================\n");
    zone_channel_mapping_lock.unlock();

    fclose(fd);
    printf("Zone-channel mappings dumped to %s\n", filename.c_str());
}

char* tmp_flush_buffer = static_cast<char*>(NexFS::allocateAlignedBuffer(ZONE_PAGE_SIZE));

namespace NexFS {
    std::vector<long long> gc_start_time;
    std::vector<long long> gc_end_time;
    double getCacheHitRatio();
}

std::unordered_set<int> selected_victim_logs;

void NexFS::background_gc_flush_thread() {
// monitor the log and do the GC
    printf("Background GC thread started.\n");
    int cnt = 0;
    while (!NexFS::stop_flag) {
        cnt++;
        // reclaim the log, that have the highest invalid ratio one by one, until the free space reaches the percentage
        printf("[%d]Current free space percentage: %f %f, cache hit ratio: %f\n", cnt, NexFS::absolute_free_space_ratio(), NexFS::FREE_BLK_GC_RATIO_HIGHWATERM, NexFS::getCacheHitRatio());
        if (1 - NexFS::absolute_free_space_ratio() >= NexFS::FREE_BLK_GC_RATIO_HIGHWATERM) {
            selected_victim_logs.clear();
            while (1 - NexFS::absolute_free_space_ratio() >= NexFS::FREE_BLK_GC_RATIO_LOWWATERM) {
                // add time measurement
                auto start = std::chrono::high_resolution_clock::now();
                float free_block_ratio = 1 - NexFS::absolute_free_space_ratio();
                float required_block_ratio = free_block_ratio - NexFS::FREE_BLK_GC_RATIO_LOWWATERM;
                float required_free_blocks = required_block_ratio * _ssd->get_num_blocks();
                std::vector<int> victim_logs;
                std::vector<int> blocks_to_erase;
                int num_zones_erasure = 0;
                double total_invalid_ratio = 0.0;
                double log_cnt = 0.0;
                NexFS::print_victim_log_znsplus();
                while (required_free_blocks > 0) {
                    // printf("Required block ratio: %f\n", required_block_ratio);
                    int _logID = NexFS::select_victim_log_znsplus();
                    if (num_zones_erasure >= 2) {
                        break;
                    }
                    if (_logID != -1) {
                        // int _logInvalidRatio = logs[_logID]->get_invalid_ratio();
                        int _logInvalidPages = logs[_logID]->get_potential_invalid_pages();
                        printf("Victim log %d found, invalid pages %d, cache hit ratio %f\n", _logID, _logInvalidPages, NexFS::getCacheHitRatio());
                        victim_logs.push_back(_logID);
                        total_invalid_ratio += logs[_logID]->get_invalid_ratio();
                        log_cnt += 1;
                        required_free_blocks -= _logInvalidPages / PAGES_PER_BLK;
                        int _logEraseBlocks = logs[_logID]->get_num_blocks_written();
                        blocks_to_erase.push_back(_logEraseBlocks);
                        printf("Required free blocks %f\n", required_free_blocks);
                        num_zones_erasure += 1;
                        continue;
                        // break;
                    } else {
                        break;
                    }
                }
                double avg_invalid = 0.0;
                if (log_cnt >= 1.0) {
                    avg_invalid = total_invalid_ratio / log_cnt;
                }
                printf("Total log reclaimed %f, avg invalid ratio %f.\n", log_cnt, avg_invalid);

                if (victim_logs.empty()) {
                    printf("[%d] No victim logs found. cache hit ratio %f\n", cnt, NexFS::getCacheHitRatio());
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                    cnt++;
                    break;
                } else {
                    printf("[%d] Victim log found!\n", cnt);
                }

                // create new logs based on the valid blocks in the victim logs
                // use allocation_scheme, do not use the page cache
                // add time measurement
                int total_valid_pages = 0;
                printf("Enough valid page reclaim found!\n");
                for (int i = 0; i < victim_logs.size(); i++) {
                    gc_reclaimed_log_size.push_back(logs[victim_logs[i]]->logMeta.valid_pages);
                    total_valid_pages += logs[victim_logs[i]]->logMeta.valid_pages;
                    printf("To reclaiming %d valid pages from log %d.\n", logs[victim_logs[i]]->logMeta.valid_pages, victim_logs[i]);
                }

                // add time measurement
                NexFS::gc_start_time.push_back(NexFS::public_get_current_time_microseconds());

                printf("Total valid pages: %d\n", total_valid_pages);
                
                // Should not continue if there is no valid pages: just do not create new log that's it
                // if (total_valid_pages == 0) {
                //     printf("[%d] No victim logs found doe to no valid pages.\n", cnt);
                //     std::this_thread::sleep_for(std::chrono::seconds(1));
                //     cnt++;
                //     continue;
                // }

                // begin change for gc optimization
                // create a std::map from logid to reqids and addrs
                std::unordered_map<int, std::vector<int>> reqids_map;
                std::unordered_map<int, std::vector<VirtAddress>> addrs_map;
                // Track actual valid pages copied (may differ from initial estimate)
                std::vector<int> actual_valid_pages_per_log;
                for (int i = 0; i < victim_logs.size(); i++) {
                    std::vector<int> reqids;
                    std::vector<VirtAddress> addrs;
                    printf("Actually reclaiming Log %d\n", victim_logs[i]);
                    // logs[victim_logs[i]]->reclaimLog_zns_plus(reqids, addrs);
                    logs[victim_logs[i]]->reclaimLog_zns_plus(reqids, addrs);
                    // printf("Reclaiming log partial %d\n", victim_logs[i]);
                    actual_valid_pages_per_log.push_back(addrs.size());
                    if (reqids.empty()) {
                        continue;
                    }
                    reqids_map[victim_logs[i]] = reqids;
                    addrs_map[victim_logs[i]] = addrs;
                }
                for (int i = 0; i < victim_logs.size(); i++) {
                    std::vector<int> reqids = reqids_map[victim_logs[i]];
                    std::vector<VirtAddress> addrs = addrs_map[victim_logs[i]];
                    for (int j = 0; j < reqids.size(); j++) {
                        // printf("Waiting for valid page read %d\n", reqids[j]);
                        _ssd->get_gcread_completion(reqids[j]);
                    }
                    for (int j = 0; j < reqids.size(); j++) {
                        // write the data to the page cache
                        // Record GC write page metadata separately from application requests
                        long long gc_write_start = NexFS::public_get_current_time_microseconds();
                        NexFS::writePage(addrs[j], nullptr, true);  // is_gc = true
                        long long gc_write_end = NexFS::public_get_current_time_microseconds();
                        NexFS::recordGCWritePage(addrs[j], victim_logs[i], gc_write_start, gc_write_end);
                    }
                    printf("Valid Page write Iteration Done. Log %d\n", logs[victim_logs[i]]->logMeta.logid);
                }

                // printf("Valid Page Write Done.\n");
                // end change for gc optimization
                // 1GB = 1024*1024*1024 bytes, 16KB per page = 16*1024 bytes
                // 1GB / 16KB = 65536 pages per zone reclaimed
                const int SIMULATED_INVALID_PAGES_PER_ZONE = 65536 / 4;
                for (int i = 0; i < victim_logs.size(); i++) {
                    logs[victim_logs[i]]->lockGC();
                    logs[victim_logs[i]]->get_zone()->erase_up_until(blocks_to_erase[i]);
                    // logs[victim_logs[i]]->get_zone()->erase();
                    logs[victim_logs[i]]->unlockGC();
                    // Add 1GB of simulated invalid pages to SSD for each zone reclaimed
                    _ssd->add_simulated_invalid_pages(SIMULATED_INVALID_PAGES_PER_ZONE);
                    printf("Zone Erase Done. Log %d\n", logs[victim_logs[i]]->logMeta.logid);
                }
                auto end = std::chrono::high_resolution_clock::now();
                long long batch_gc_end_time = NexFS::public_get_current_time_microseconds();
                NexFS::gc_end_time.push_back(batch_gc_end_time);

                // Record GC log info for each victim log
                // Use actual_valid_pages_per_log (from reclaimLog_zns_plus) instead of gc_reclaimed_log_size (pre-computed estimate)
                long long batch_gc_start_time = NexFS::gc_start_time.back();
                for (int i = 0; i < victim_logs.size(); i++) {
                    int log_id = victim_logs[i];
                    double invalid_ratio = logs[log_id]->get_invalid_ratio();
                    double unallocated_ratio = logs[log_id]->get_unallocated_percentage();
                    double valid_page_ratio = 1.0 - invalid_ratio - unallocated_ratio;
                    int valid_page_count = actual_valid_pages_per_log[i];
                    int total_blocks_erased = blocks_to_erase[i];
                    int total_capacity = logs[log_id]->logMeta.log_size;
                    NexFS::recordGCLogInfo(log_id, valid_page_ratio, valid_page_count,
                                           total_blocks_erased, total_capacity,
                                           batch_gc_start_time, batch_gc_end_time);
                }
                gc_time.push_back(std::chrono::duration_cast<std::chrono::microseconds>(end - start).count());
                // assert(new_logs.size() == 0);
                // if (!new_logs.empty()) {
                    // printf("Giving partial full block to allocscheme %d\n", new_logs[0]);
                    // give_partial_full_block_to_allocscheme(current_new_log_id);
                    // for (int i = 0; i < new_logs.size(); i++) {
                    //     give_partial_full_block_to_allocscheme(new_logs[i]);
                    // }
                // }
                std::this_thread::sleep_for(std::chrono::seconds(1));
                cnt++;
                if (num_zones_erasure > 5) {
                    break;
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}

int static_rr_large_zone_znsplus = 0;

int static_rr_large_zone_reverse_znsplus = 0;


void NexFS::background_gc_zns_plus_thread() {
// monitor the log and do the GC
    printf("Background GC thread started.\n");
    int cnt = 0;
    while (!NexFS::stop_flag) {
        cnt++;
        // reclaim the log, that have the highest invalid ratio one by one, until the free space reaches the percentage
        printf("[%d]Current free space percentage: %f %f\n", cnt, NexFS::absolute_free_space_ratio(), NexFS::FREE_BLK_GC_RATIO_HIGHWATERM);
        if (1 - NexFS::absolute_free_space_ratio() >= NexFS::FREE_BLK_GC_RATIO_HIGHWATERM) {
            selected_victim_logs.clear();
            while (1 - NexFS::absolute_free_space_ratio() >= NexFS::FREE_BLK_GC_RATIO_LOWWATERM) {
                // add time measurement
                auto start = std::chrono::high_resolution_clock::now();
                long long batch_gc_start_time_znsplus = NexFS::public_get_current_time_microseconds();
                float free_block_ratio = 1 - NexFS::absolute_free_space_ratio();
                float required_block_ratio = free_block_ratio - NexFS::FREE_BLK_GC_RATIO_LOWWATERM;
                float required_free_blocks = required_block_ratio * _ssd->get_num_blocks();
                std::vector<int> victim_logs;
                std::vector<int> blocks_to_erase;
                int num_zones_erasure = 0;
                NexFS::print_victim_log_znsplus();
                while (required_free_blocks > 0) {
                    // printf("Required block ratio: %f\n", required_block_ratio);
                    int _logID = NexFS::select_victim_log_znsplus();
                    if (num_zones_erasure >= 2) {
                        break;
                    }
                    if (_logID != -1) {
                        // int _logInvalidRatio = logs[_logID]->get_invalid_ratio();
                        int _logInvalidPages = logs[_logID]->get_potential_invalid_pages();
                        printf("Victim log %d found, invalid pages %d\n", _logID, _logInvalidPages);
                        victim_logs.push_back(_logID);
                        int _logEraseBlocks = logs[_logID]->get_num_blocks_written();
                        blocks_to_erase.push_back(_logEraseBlocks);
                        required_free_blocks -= _logInvalidPages / PAGES_PER_BLK;
                        printf("Required free blocks %f\n", required_free_blocks);
                        num_zones_erasure += 1;
                    }
                    else {
                        break;
                    }
                }

                if (victim_logs.empty()) {
                    printf("[%d] No victim logs found.\n", cnt);
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                    cnt++;
                    break;
                }

                // create new logs based on the valid blocks in the victim logs
                // use allocation_scheme, do not use the page cache
                int total_valid_pages = 0;
                for (int i = 0; i < victim_logs.size(); i++) {
                    gc_reclaimed_log_size.push_back(logs[victim_logs[i]]->logMeta.valid_pages);
                    total_valid_pages += logs[victim_logs[i]]->logMeta.valid_pages;
                }

                printf("Total valid pages: %d\n", total_valid_pages);
                // if (total_valid_pages == 0) {
                //     printf("[%d] No victim logs found due to no valid pages.\n", cnt);
                //     std::this_thread::sleep_for(std::chrono::seconds(1));
                //     cnt++;
                //     continue;
                // }

                std::vector<int> new_logs;
                while (total_valid_pages > 0) {
                    // create a new log
                    printf("Creating new log for the valid pages\n");
                    int log_id = -1;
                    // GC zones get priority 1 (latency-critical) so they can be used by latency-critical workloads
                    int gc_zone_prio = 1;
                    // Canonical eZNS GC destination zones use the same geometry as
                    // large_zone; aux (harvest) zones are created on the write path,
                    // not by GC. GC destination zones are reused via partial_full_blocks,
                    // so full-sized zones provide capacity for new writes after GC.
                    log_id = NexFS::createLog(_ssd, LARGE_ZONE_CHL, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK, gc_zone_prio);
                    total_valid_pages -= logs[log_id]->logMeta.unallocated_pages;
                    printf("New log created: %d\n", log_id);
                    printf("Total valid pages left: %d\n", total_valid_pages);
                    new_logs.push_back(log_id);
                }

                // Valid page copy only if new_logs is not empty (i.e., there are valid pages to copy)
                int current_new_log_id = -1;
                // Track actual valid pages copied (may differ from initial estimate)
                std::vector<int> actual_valid_pages_per_log(victim_logs.size(), 0);
                if (!new_logs.empty()) {
                    current_new_log_id = new_logs[0];
                    new_logs.erase(new_logs.begin());

                    // create a std::map from logid to reqids and addrs
                    std::unordered_map<int, std::vector<int>> reqids_map;
                    std::unordered_map<int, std::vector<VirtAddress>> addrs_map;
                    for (int i = 0; i < victim_logs.size(); i++) {
                        std::vector<int> reqids;
                        std::vector<VirtAddress> addrs;
                        logs[victim_logs[i]]->reclaimLog_zns_plus(reqids, addrs);
                        printf("Actually Reclaiming log %d\n", victim_logs[i]);
                        actual_valid_pages_per_log[i] = addrs.size();
                        reqids_map[victim_logs[i]] = reqids;
                        addrs_map[victim_logs[i]] = addrs;
                    }

                    for (int i = 0; i < victim_logs.size(); i++) {
                        std::vector<int> reqids = reqids_map[victim_logs[i]];
                        std::vector<VirtAddress> addrs = addrs_map[victim_logs[i]];

                        for (int j = 0; j < reqids.size(); j++) {
                            // printf("Waiting for valid page read %d\n", reqids[j]);
                            _ssd->get_gcread_completion(reqids[j]);
                            if (!NexFS::allocateFromLog(current_new_log_id, ZONE_PAGE_SIZE)){
                                // Switch to next new log if current one is full
                                if (new_logs.empty()) {
                                    // Create a new log on-the-fly if we run out
                                    // (can happen if valid pages increased since initial calculation)
                                    int new_log_id;
                                    // On-the-fly zones use smaller size to reduce space waste
                                    new_log_id = NexFS::createLog(_ssd, LARGE_ZONE_CHL, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK / 4, 0);
                                    printf("Created new log on-the-fly for extra valid pages: %d\n", new_log_id);
                                    new_logs.push_back(new_log_id);
                                }
                                current_new_log_id = new_logs[0];
                                new_logs.erase(new_logs.begin());
                                assert(NexFS::allocateFromLog(current_new_log_id,ZONE_PAGE_SIZE));
                            }

                            // Record GC write page metadata separately from application requests
                            long long gc_write_start = NexFS::public_get_current_time_microseconds();
                            IORequest* req = new IORequest(tmp_flush_buffer, 16384, 1,current_new_log_id, 0, addrs[j],  IOCallbackWriteUpdOnly, true);
                            int inode_category = getInodeCategory(addrs[j].inode);
                            req->category = inode_category;
                            req->is_gc_write = true;  // Mark as GC write
                            // printf("submit backgroud flushwrite io %d for evict page\n",node->cache_offset);
                            NexFS::submit_io_request(req);
                            long long gc_write_end = NexFS::public_get_current_time_microseconds();
                            NexFS::recordGCWritePage(addrs[j], victim_logs[i], gc_write_start, gc_write_end);
                        }
                        printf("Valid Page write Done. Log %d\n", logs[victim_logs[i]]->logMeta.logid);
                    }
                } else {
                    printf("No valid pages to copy, skipping valid page copy.\n");
                }


                // 1GB = 1024*1024*1024 bytes, 16KB per page = 16*1024 bytes
                // 1GB / 16KB = 65536 pages per zone reclaimed
                const int SIMULATED_INVALID_PAGES_PER_ZONE = 65536 / 4;
                for (int i = 0; i < victim_logs.size(); i++) {
                    logs[victim_logs[i]]->lockGC();
                    logs[victim_logs[i]]->get_zone()->erase();
                    logs[victim_logs[i]]->unlockGC();
                    // Add 1GB of simulated invalid pages to SSD for each zone reclaimed
                    _ssd->add_simulated_invalid_pages(SIMULATED_INVALID_PAGES_PER_ZONE);
                    printf("Zone Erase Done. Log %d\n", logs[victim_logs[i]]->logMeta.logid);
                }
                auto end = std::chrono::high_resolution_clock::now();
                long long batch_gc_end_time_znsplus = NexFS::public_get_current_time_microseconds();
                gc_time.push_back(std::chrono::duration_cast<std::chrono::microseconds>(end - start).count());

                // Record GC log info for each victim log
                // Use actual_valid_pages_per_log (from reclaimLog_zns_plus) instead of gc_reclaimed_log_size (pre-computed estimate)
                for (int i = 0; i < victim_logs.size(); i++) {
                    int log_id = victim_logs[i];
                    double invalid_ratio = logs[log_id]->get_invalid_ratio();
                    double unallocated_ratio = logs[log_id]->get_unallocated_percentage();
                    double valid_page_ratio = 1.0 - invalid_ratio - unallocated_ratio;
                    int valid_page_count = actual_valid_pages_per_log[i];
                    int total_blocks_erased = blocks_to_erase[i];
                    int total_capacity = logs[log_id]->logMeta.log_size;
                    NexFS::recordGCLogInfo(log_id, valid_page_ratio, valid_page_count,
                                           total_blocks_erased, total_capacity,
                                           batch_gc_start_time_znsplus, batch_gc_end_time_znsplus);
                }

                // Give partial full blocks back to allocation scheme
                if (current_new_log_id != -1) {
                    give_partial_full_block_to_allocscheme(current_new_log_id);
                }
                for (int i = 0; i < new_logs.size(); i++) {
                    give_partial_full_block_to_allocscheme(new_logs[i]);
                }
                std::this_thread::sleep_for(std::chrono::seconds(1));
                cnt++;
                if (num_zones_erasure > 5) {
                    break;
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}

// void NexFS::background_gc_bio_thread() {
// // monitor the log and do the GC
//     printf("Background GC thread started.\n");
//     int cnt = 0;
//     while (1) {
//         cnt++;
//         // reclaim the log, that have the highest invalid ratio one by one, until the free space reaches the percentage
//         printf("[%d]Current free space percentage: %f %f\n", cnt, NexFS::absolute_free_space_ratio(), NexFS::FREE_BLK_GC_RATIO_HIGHWATERM);
//         if (1 - NexFS::absolute_free_space_ratio() >= NexFS::FREE_BLK_GC_RATIO_HIGHWATERM) {
//             while (1 - NexFS::absolute_free_space_ratio() >= NexFS::FREE_BLK_GC_RATIO_LOWWATERM) {
//                 // add time measurement
//                 auto start = std::chrono::high_resolution_clock::now();
//                 float free_block_ratio = 1 - NexFS::absolute_free_space_ratio();
//                 float required_block_ratio = free_block_ratio - NexFS::FREE_BLK_GC_RATIO_LOWWATERM;
//                 float required_free_blocks = required_block_ratio * _ssd->get_num_blocks();
//                 std::vector<int> victim_logs;
//                 while (required_free_blocks > 0) {
//                     // printf("Required block ratio: %f\n", required_block_ratio);
//                     int _logID = NexFS::select_victim_log_znsplus();
//                     if (_logID != -1) {
//                         // int _logInvalidRatio = logs[_logID]->get_invalid_ratio();
//                         int _logInvalidPages = logs[_logID]->get_potential_invalid_pages();
//                         printf("Victim log %d found, invalid pages %d\n", _logID, _logInvalidPages);
//                         victim_logs.push_back(_logID);
//                         required_free_blocks -= _logInvalidPages / PAGES_PER_BLK;
//                         printf("Required free blocks %f\n", required_free_blocks);
//                     }
//                     else {
//                         break;
//                     }
//                     if (victim_logs.size() > 4) {
//                         break;
//                     }
//                 }

//                 if (victim_logs.empty()) {
//                     printf("[%d] No victim logs found.\n", cnt);
//                     std::this_thread::sleep_for(std::chrono::seconds(1));
//                     // if (NexFS::stop_flag) {
//                     //     return;
//                     // }
//                     cnt++;
//                     continue;
//                 }

//                 // create new logs based on the valid blocks in the victim logs
//                 // use allocation_scheme, do not use the page cache
//                 int total_valid_pages = 0;
//                 for (int i = 0; i < victim_logs.size(); i++) {
//                     gc_reclaimed_log_size.push_back(logs[victim_logs[i]]->logMeta.valid_pages);
//                     total_valid_pages += logs[victim_logs[i]]->logMeta.valid_pages;
//                 }

//                 printf("Total valid pages: %d\n", total_valid_pages);
//                 if (total_valid_pages <= 0) {
//                     printf("[%d] No victim logs found.\n", cnt);
//                     std::this_thread::sleep_for(std::chrono::seconds(1));
//                     cnt++;
//                     continue;
//                 }

//                 std::vector<int> new_logs;
//                 while (total_valid_pages > 0) {
//                     // create a new log
//                     printf("Creating new log\n");
//                     int log_id = -1;
//                     if (_config->exec_type == 0) {
//                         if (_config->baseline_name == "ezns") {
//                             log_id = NexFS::createLog(_ssd, eZNS_LARGE_ZONE_CHL, eZNS_LARGE_ZONE_DIE, eZNS_LARGE_ZONE_PLANE, eZNS_LARGE_ZONE_BLOCK, 0);
//                         } else {
//                             log_id = NexFS::createLog(_ssd, LARGE_ZONE_CHL, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK, 0);
//                         }

//                     } else {
//                         log_id = NexFS::createLog(_ssd, LARGE_ZONE_CHL, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK, 0);
//                         // if (_config->baseline_name == "ezns") {
//                         // if (inode_category == 1) {
//                         //     log_id = NexFS::createLog(_ssd, LARGE_ZONE_CHL, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK, 1, false, static_rr_large_zone_znsplus);
//                         //     static_rr_large_zone_znsplus = (static_rr_large_zone + 4) % 8;
//                         // } else {
//                         //     log_id = NexFS::createLog(_ssd, 8, eZNS_LARGE_ZONE_DIE, eZNS_LARGE_ZONE_PLANE, eZNS_LARGE_ZONE_BLOCK, 1, true, 16 - static_rr_large_zone_reverse_znsplus);
//                         //     static_rr_large_zone_reverse_znsplus = (static_rr_large_zone_reverse + 4) % 8;
//                         // }
//                         // } else {
//                         //     log_id = NexFS::createLog(_ssd, LARGE_ZONE_CHL, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK, 1);
//                         // }
//                     }
//                     // if (_config->exec_type == 0) {
//                     //     log_id = NexFS::createLog(_ssd, LARGE_ZONE_CHL, LARGE_ZONE_DIE, LARGE_ZONE_PLANE,   LARGE_ZONE_BLOCK, 1);
//                     // } else {
//                     //     log_id = NexFS::createLog(_ssd, LARGE_ZONE_CHL, LARGE_ZONE_DIE, LARGE_ZONE_PLANE,   LARGE_ZONE_BLOCK, 1);
//                     // }
//                     total_valid_pages -= logs[log_id]->logMeta.unallocated_pages;
//                     printf("New log created: %d\n", log_id);
//                     printf("Total valid pages left: %d\n", total_valid_pages);
//                     new_logs.push_back(log_id);
//                 }

//                 assert(!new_logs.empty());
//                 int current_new_log_id = new_logs[0];
//                 new_logs.erase(new_logs.begin());


//                 // create a std::map from logid to reqids and addrs
//                 std::unordered_map<int, std::vector<int>> reqids_map;
//                 std::unordered_map<int, std::vector<VirtAddress>> addrs_map;
//                 for (int i = 0; i < victim_logs.size(); i++) {
//                     std::vector<int> reqids;
//                     std::vector<VirtAddress> addrs;
//                     logs[victim_logs[i]]->reclaimLog_zns_plus(reqids, addrs);
//                     printf("Reclaiming log %d\n", victim_logs[i]);
//                     reqids_map[victim_logs[i]] = reqids;
//                     addrs_map[victim_logs[i]] = addrs;

//                 }

//                 for (int i = 0; i < victim_logs.size(); i++) {
//                     std::vector<int> reqids = reqids_map[victim_logs[i]];
//                     std::vector<VirtAddress> addrs = addrs_map[victim_logs[i]];

//                     for (int j = 0; j < reqids.size(); j++) {
//                         // printf("Waiting for valid page read %d\n", reqids[j]);
//                         _ssd->get_gcread_completion(reqids[j]);
//                         if (!NexFS::allocateFromLog(current_new_log_id, ZONE_PAGE_SIZE)){
//                             assert(!new_logs.empty());
//                             current_new_log_id = new_logs[0];
//                             new_logs.erase(new_logs.begin());
//                             assert(NexFS::allocateFromLog(current_new_log_id,ZONE_PAGE_SIZE));
//                         }


//                         IORequest* req = new IORequest(tmp_flush_buffer, 16384, 1,current_new_log_id, 0, addrs[j],  IOCallbackWriteUpdOnly, true);
//                         int inode_category = getInodeCategory(addrs[j].inode);
//                         req->category = inode_category;
//                         // printf("submit backgroud flushwrite io %d for evict page\n",node->cache_offset);
//                         NexFS::submit_io_request(req);
//                     }
//                     printf("Valid Page write Done.\n", logs[victim_logs[i]]->logMeta.logid);
//                 }
//                 for (int i = 0; i < victim_logs.size(); i++) {
//                     logs[victim_logs[i]]->lockGC();
//                     logs[victim_logs[i]]->get_zone()->erase();
//                     logs[victim_logs[i]]->unlockGC();
//                     printf("Zone Erase Done.\n", logs[victim_logs[i]]->logMeta.logid);
//                 }
//                 auto end = std::chrono::high_resolution_clock::now();
//                 gc_time.push_back(std::chrono::duration_cast<std::chrono::microseconds>(end - start).count());
//                 // assert(new_logs.size() == 0);
//                 // if (!new_logs.empty()) {
//                     // printf("Giving partial full block to allocscheme %d\n", new_logs[0]);
//                 give_partial_full_block_to_allocscheme(current_new_log_id);
//                 for (int i = 0; i < new_logs.size(); i++) {
//                     give_partial_full_block_to_allocscheme(new_logs[i]);
//                 }
//                 // }
//                 std::this_thread::sleep_for(std::chrono::seconds(1));
//                 cnt++;
//             }
//         }
//         std::this_thread::sleep_for(std::chrono::seconds(1));
//         // if (NexFS::stop_flag) {
//         //     return;
//         // }
//     }
// }


int NexFS::select_victim_log() {
    // select the log with the highest invalid ratio
    double max_invalid_ratio = 0;
    if (_config->workload_name == "auctionmark") {
        max_invalid_ratio = 0;
    }
    int max_invalid_log = -1;
    for (int i = 0; i < logs.size(); i++) {
        // printf("Inspecting Log %d\n", i);
        if (logs[i] == nullptr || logs[i]->isGCed) {
            continue;
        }
        // printf("Log %d invalid ratio: %f\n", i, logs[i]->get_invalid_ratio());
        double _invalid = logs[i]->get_invalid_ratio();
        double unallocated = logs[i]->get_unallocated_percentage();
        if (unallocated >= 0.9) {
            continue;
        }
        if (_invalid < 0.05) {
            continue;
        }
        if (_invalid > max_invalid_ratio) {
            max_invalid_ratio = logs[i]->get_potential_invalid_pages();
            max_invalid_log = i;
        }
    }
    return max_invalid_log;
}

int NexFS::print_victim_log_znsplus() {
    // Collect log info for sorting
    std::vector<std::tuple<int, double, double, double>> log_info; // (log_index, invalid_ratio, unallocated_ratio, total_size)

    for (int i = 0; i < logs.size(); i++) {
        if (logs[i] == nullptr || logs[i]->isGCed || selected_victim_logs.count(i)) {
            continue;
        }
        double _invalid = logs[i]->get_invalid_ratio();
        double _unallocated = logs[i]->get_unallocated_percentage();
        double _total_size = (_invalid > 0) ? logs[i]->get_potential_invalid_pages() / _invalid * 16384 : 0;
        log_info.push_back(std::make_tuple(i, _invalid, _unallocated, _total_size));
    }

    // Sort by invalid ratio in descending order
    std::sort(log_info.begin(), log_info.end(), [](const auto& a, const auto& b) {
        return std::get<1>(a) > std::get<1>(b);
    });

    // Print sorted logs
    for (const auto& info : log_info) {
        printf("------ Log %d invalid ratio: %f, unallocated ratio: %f, total size %f \n",
               std::get<0>(info), std::get<1>(info), std::get<2>(info), std::get<3>(info));
    }
    return 0;
};

// aware of the previous gced zones, this method should always be used
int NexFS::select_victim_log_znsplus() {
    bool is_prediction_baseline = (_config->baseline_name == "ground_truth" ||
                                    _config->baseline_name == "prediction" ||
                                    _config->baseline_name == "prediction_nobw" ||
                                    _config->baseline_name == "prediction_noow" ||
                                    _config->baseline_name == "prediction_nosz" ||
                                    _config->baseline_name == "prediction_noiso" ||
                                    _config->baseline_name == "pretrained" ||
                                    _config->baseline_name == "drifted");

    if (is_prediction_baseline) {
        // Cost-benefit GC victim selection for prediction baselines.
        // score = net_freed / (1 + blocks_for_valid)
        // Prefers zones that free the most blocks relative to valid data cost.
        double best_score = 0.0;
        int best_log = -1;
        int best_valid_pages = 0;
        double best_invalid = 0.0;
        double best_unallocated = 0.0;
        for (int i = 0; i < logs.size(); i++) {
            if (logs[i] == nullptr || logs[i]->isGCed || selected_victim_logs.count(i)) {
                continue;
            }
            double _invalid = logs[i]->get_invalid_ratio();
            double _unallocated = logs[i]->get_unallocated_percentage();
            if (_unallocated >= 0.9) continue;
            int written_pages = logs[i]->getWrittenPages();
            if (written_pages < PAGES_PER_BLK) {
                continue;  // Skip zones with barely any data
            }
            int invalid_pages = logs[i]->get_potential_invalid_pages();
            int valid_pages = written_pages - invalid_pages;
            if (valid_pages < 0) valid_pages = 0;
            int blocks_written = logs[i]->get_num_blocks_written();
            double blocks_for_valid = (double)valid_pages / PAGES_PER_BLK;
            double net_freed = blocks_written - blocks_for_valid;
            if (net_freed < 3.0) continue;
            // All GT-bucket zones now have equal capacity (blocks scaled
            // inversely with channel width), so no width penalty is needed.
            double score = net_freed / (1.0 + blocks_for_valid);
            if (score > best_score) {
                best_score = score;
                best_log = i;
                best_valid_pages = valid_pages;
                best_invalid = _invalid;
                best_unallocated = _unallocated;
            }
        }
        if (best_log != -1) {
            selected_victim_logs.insert(best_log);
            printf("Victim Log %d Selected (cost-benefit), score %f, valid_pages %d, invalid ratio %f, unallocated ratio %f\n",
                   best_log, best_score, best_valid_pages, best_invalid, best_unallocated);
        }
        return best_log;
    }

    // Default: select the log with the highest invalid ratio
    double max_invalid_ratio = 0.05;
    int max_invalid_log = -1;
    double unallocated_cache = -1.0;
    for (int i = 0; i < logs.size(); i++) {
        if (logs[i] == nullptr || logs[i]->isGCed || selected_victim_logs.count(i)) {
            continue;
        }
        double _invalid = logs[i]->get_invalid_ratio();
        double _unallocated = logs[i]->get_unallocated_percentage();

        if (_unallocated >= 0.9) {
            continue;
        }
        if (logs[i]->get_invalid_ratio() > max_invalid_ratio) {
            max_invalid_ratio = logs[i]->get_invalid_ratio();
            max_invalid_log = i;
            unallocated_cache = _unallocated;
        }
    }
    if (max_invalid_log != -1) {
        selected_victim_logs.insert(max_invalid_log);
        printf("Victim Log %d Selected, invalid ratio %f, unallocated ratio %f\n", max_invalid_log, max_invalid_ratio, unallocated_cache);
    }

    return max_invalid_log;
}


// calculated based on the really written pages
double NexFS::absolute_free_space_ratio() {
    // select the log with the highest invalid ratio
    int total_pages_in_ssd = _ssd->get_num_pages();
    int total_occupied_pages = 0;
    for (int i = 0; i < logs.size(); i++) {
        if (logs[i] == nullptr || logs[i]->isGCed || logs[i]->isPageCopied) {
            continue;
        }
        total_occupied_pages += logs[i]->getWrittenPages();
    }
    double free_space_ratio = (double)(total_pages_in_ssd - total_occupied_pages) / total_pages_in_ssd;
    return free_space_ratio;
}


void NexFS::updateReverseMapping(int logId, PhyAddress addr, VirtAddress va) {
    if (logId < 0 || ((unsigned int)logId >= logs.size())) {
        LOG_PRINT_ERROR("Invalid log id in updaet reverse mapping:" << logId);
        return;
    }
    if (logs[logId] == nullptr) {
        return;
    }
    logs[logId]->logMetaLock.lock();
    logs[logId]->logMeta.log_reverse_mapping[addr] = va;
    logs[logId]->logMetaLock.unlock();
}

void NexFS::updateLogProfile(int logId, int size, int latency, int offset, int rw) {
    if (logId < 0 || ((unsigned int)logId >= logs.size())) {
        LOG_PRINT_ERROR("Invalid log id in update log profile:" << logId);
        return;
    }
    if (logs[logId] == nullptr) {
        return;
    }
    if (rw == 0) {
        logs[logId]->read_request_profile(size, latency);
    } else {
        logs[logId]->write_request_profile(size, latency, offset);
    }
}

void NexFS::updateReadCompleteLog(int logId, int latency) {
    if (logId < 0 || ((unsigned int)logId >= logs.size())) {
        // LOG_PRINT_ERROR("Invalid log id in update read complete log:" << logId);
        return;
    }
    if (logs[logId] == nullptr) {
        return;
    }
    logs[logId]->readReqCompletedForLog(latency);
}

// reqCompleteLog()

void NexFS::reqCompleteLog(int logId) {
    if (logId < 0 || ((unsigned int)logId >= logs.size())) {
        // LOG_PRINT_ERROR("Invalid log id in update read complete log:" << logId);
        return;
    }
    if (logs[logId] == nullptr) {
        return;
    }
    logs[logId]->reqCompleteLog();
}

// Canonical eZNS: decrement the per-zone write queue depth on write completion.
// Called alongside reqCompleteLog from background_iocomplete_write_thread so the
// counter stays consistent with the fetch_add at the write submission site.
void NexFS::writeReqCompleteLog(int logId) {
    if (logId < 0 || ((unsigned int)logId >= logs.size())) {
        return;
    }
    if (logs[logId] == nullptr) {
        return;
    }
    logs[logId]->writeReqCompletedForLog();
}

void NexFS::markInvalid(int logId, int offset, bool from_overwrite) {
    if (logId < 0 || ((unsigned int)logId >= logs.size())) {
        LOG_PRINT_ERROR("Invalid log id make invalid:" << logId);
        return;
    }
    else if (logs[logId] == nullptr) {
        return;
    }
    // printf("Marking invalid %d %d\n", logId, offset);
    logs[logId]->make_invalid(offset, from_overwrite);
}

Log::Log() {
    creation_time = NexFS::public_get_current_time_microseconds();
    LOG_PRINT_ERROR("Invalid constructor.");
    exit(1);
    // storageDevice = nullptr;
    logSize = 0;
    logOffset.store(0);
};

Log::Log(SSD* ssd, Zone* zone, bool reverse, int start_chl) {
    _expected_invalid_ratio = -1;
    _expected_bandwidth = -1;
    _expected_used_bandwidth = 0;
    _expected_used_capacity = 0;
    expected_capacity = 0;
    if (!reverse) {
        ssd->register_zone_begin_chl(zone, start_chl);
    } else {
        ssd->register_zone_end_chl(zone, start_chl);
    }
    _zone = zone;
    logOffset.store(0);
    logSize = zone->get_size();
    prio = zone->get_priority();
    logMeta.start_time = time(nullptr);
    logMeta.current_checkpoint_time = logMeta.start_time;
    for (int i = 0; i < CIRC_BUFFER_SIZE; i++) {
        logMeta.profile_readbw[i] = 0;
        logMeta.profile_writebw[i] = 0;
    }
    logMeta.logid = logs.size();
    logMeta.log_bitmap = new NexFS::BitMap(logSize);
    logMeta.log_bw = zone->get_bw();
    logMeta.log_priority = zone->get_priority();
    logMeta.log_size = logSize;
    // FIXME, add prediction on files
    logMeta.log_invalid_ratio = -1.0;
    // logMeta.log_bw = zone->get_bw();
    logMeta.valid_pages = 0;
    logMeta.invalid_pages = 0;
    logMeta.unallocated_pages = logSize;
    isGCed = false;
    isPageCopied = false;
    read_congestion_window_size = eZNS_CONGESTION_WINDOW_SIZE;
    on_the_fly_requests = 0;
    all_on_the_fly_requests = 0;
    write_on_the_fly_requests = 0;
    creation_time = NexFS::public_get_current_time_microseconds();

    // Record zone-to-channel mapping
    zone_channel_mapping_lock.lock();
    std::vector<int> channel_ids = _zone->get_channels();
    zone_channel_mappings.push_back(std::make_tuple(logMeta.logid, channel_ids));
    zone_channel_mapping_lock.unlock();
}

Log::Log(SSD* ssd, Zone* zone) {
    _expected_invalid_ratio = -1;
    _expected_bandwidth = -1;
    _expected_used_bandwidth = 0;
    _expected_used_capacity = 0;
    expected_capacity = 0;
    ssd->register_zone(zone);
    _zone = zone;
    logOffset.store(0);
    logSize = zone->get_size();
    prio = zone->get_priority();
    logMeta.start_time = time(nullptr);
    logMeta.current_checkpoint_time = logMeta.start_time;
    for (int i = 0; i < CIRC_BUFFER_SIZE; i++) {
        logMeta.profile_readbw[i] = 0;
        logMeta.profile_writebw[i] = 0;
    }
    logMeta.logid = logs.size();
    logMeta.log_bitmap = new NexFS::BitMap(logSize);
    logMeta.log_bw = zone->get_bw();
    logMeta.log_priority = zone->get_priority();
    logMeta.log_size = logSize;
    // FIXME, add prediction on files
    logMeta.log_invalid_ratio = -1.0;
    // logMeta.log_bw = zone->get_bw();
    logMeta.valid_pages = 0;
    logMeta.invalid_pages = 0;
    logMeta.unallocated_pages = logSize ;
    isGCed = false;
    isPageCopied = false;
    read_congestion_window_size = eZNS_CONGESTION_WINDOW_SIZE;
    on_the_fly_requests = 0;
    all_on_the_fly_requests = 0;
    write_on_the_fly_requests = 0;
    creation_time = NexFS::public_get_current_time_microseconds();

    // Record zone-to-channel mapping
    zone_channel_mapping_lock.lock();
    std::vector<int> channel_ids = _zone->get_channels();
    zone_channel_mappings.push_back(std::make_tuple(logMeta.logid, channel_ids));
    zone_channel_mapping_lock.unlock();
};

Log::~Log() {
    // if (storageDevice != nullptr) {
    //     delete storageDevice;
    // }
};

int Log::appendtoLog(char* buffer, int size, int uid) {
    // printf("Append to log %d, size %d, uid %d\n", logMeta.logid, size, uid);
    // shared lock the gcLock
    if (isGCed) {
        // LOG_PRINT_ERROR("Log is being GCed.");
        return -1;
    }
    if (isPageCopied) {
        // LOG_PRINT_ERROR("Log is being GCed.");
        return -1;
    }
    std::shared_lock<std::shared_timed_mutex> lock(gcLock, std::try_to_lock);
    if (!lock.owns_lock()) {
        return -1;
    }
    if (isGCed) {
        // LOG_PRINT_ERROR("Log is being GCed.");
        return -1;
    }
    if (isPageCopied) {
        // LOG_PRINT_ERROR("Log is being GCed.");
        return -1;
    }
    // write_request_profile(size);
    all_on_the_fly_requests.fetch_add(1);
    write_on_the_fly_requests.fetch_add(1);
    return _zone->append(buffer, uid);
}

bool NexFS::allocateFromLog(int logId, int size) {
    if (logId < 0 || ((unsigned int)logId >= logs.size())) {
        LOG_PRINT_ERROR("Invalid log id allocate from log." << logId);
        return false;
    }
    if (logs[logId] == nullptr) {
        printf("No Such Log %d.\n", logId);
        return false;
    }
    bool res = logs[logId]->allocateFromLog(size);
    // if (!res) {
    //     printf("DEBUG: allocating from %d failed.\n", logId);
    // }
    return res;
}

bool Log::readfromLog(char* buffer, int size, int offset, int uid, bool regenerated) {
    // printf("Read from log %d, offset %d, uid %d\n", logMeta.logid, offset, uid);
    if (offset < 0 || offset >= logOffset.load()) {
        LOG_PRINT_ERROR("Invalid offset." << offset);
        exit(1);
        // return false;
    }

    if (size != ZONE_PAGE_SIZE) {
        LOG_PRINT_ERROR("Zone only support page read.");
        // return false;
        exit(1);
    }

    if (isGCed) {
        // LOG_PRINT_ERROR("Log is being GCed.");
        return false;
    }
    
    std::shared_lock<std::shared_timed_mutex> lock(gcLock, std::try_to_lock);
    if (!lock.owns_lock()) {
        return false;
    }
    if (isGCed) {
        // Data is being erased — reads must fail and regenerate.
        // Note: isPageCopied alone does NOT block reads; during valid page
        // copy the data is still physically on the zone, so reads can proceed.
        return false;
    }
    bool block_by_congestion = false;
    
    if (_config->baseline_name == "ezns") {
        congestionLock.lock();
        if (read_congestion_window_size <= on_the_fly_requests) {
            block_by_congestion = true; 
        } else {
            on_the_fly_requests++;
        }
        congestionLock.unlock();
    }
    if (_config->baseline_name == "ezns" && block_by_congestion && !regenerated) {
        // printf("Read from log %d, offset %d, uid %d blocked by congestion\n", logMeta.logid, offset, uid);
        return false;
    }
    all_on_the_fly_requests.fetch_add(1);
    _zone->read(buffer, offset, false, uid);
    return true;
}

void* NexFS::allocateAlignedBuffer(off_t size) {
    void* buffer;
    // this is for O_DIRECT accesses
    // if (posix_memalign(&buffer, 4096, size) != 0) {
    //     LOG_PRINT_ERROR("Failed to allocate aligned buffer.");
    //     return nullptr;
    // }
    buffer = malloc(size);
    return buffer;
}

void NexFS::freeAlignedBuffer(void* buffer) {
    free(buffer);
}

std::pair<int, int> NexFS::getChannelDieForLogOffset(int logId, int offset) {
    if (logId < 0 || (unsigned int)logId >= logs.size() || logs[logId] == nullptr) {
        return {-1, -1};
    }
    Zone* zone = logs[logId]->get_zone();
    if (zone == nullptr) {
        return {-1, -1};
    }
    return zone->get_channel_die_for_offset(offset);
}

int NexFS::createLog(SSD* ssd, Zone* zone) {
    std::unique_lock<std::shared_timed_mutex> lock(logCreateLock);
    Log* log = new Log(ssd, zone);
    logs.push_back(log);
    return logs.size() - 1;
}

int NexFS::createLog(SSD* ssd, int chl, int die, int plane, int block, int prio) {
    std::unique_lock<std::shared_timed_mutex> lock(logCreateLock);
    // Zone* zone = new Zone(logs.size(), chl, die, plane, block, prio);
    // printf("Creating Log with %d channels\n", chl);
    Zone* zone;
    if (_config->baseline_name == "ground_truth" || _config->baseline_name == "pretrained" || _config->baseline_name == "prediction"|| _config->baseline_name == "prediction_nobw" || _config->baseline_name == "prediction_noiso" ||_config->baseline_name == "prediction_noow" || _config->baseline_name == "prediction_nosz" || _config->baseline_name == "drifted") {
        zone = new Zone(logs.size(), chl, die, plane, block, prio);
    } else {
        zone = new Zone(logs.size(), chl, die, plane, block, 0);
    }
    Log* log = new Log(ssd, zone);

    logs.push_back(log);
    return logs.size() - 1;
}

int NexFS::createLog(SSD* ssd, int chl, int die, int plane, int block, int prio, bool reverse, int start_chl) {
    std::unique_lock<std::shared_timed_mutex> lock(logCreateLock);
    Zone* zone;
    if (_config->baseline_name == "ground_truth" || _config->baseline_name == "pretrained" || _config->baseline_name == "prediction" || _config->baseline_name == "prediction_nobw" ||_config->baseline_name == "prediction_noiso" ||_config->baseline_name == "prediction_noow" ||_config->baseline_name == "prediction_nosz" || _config->baseline_name == "drifted") {
        zone = new Zone(logs.size(), chl, die, plane, block, prio);
    } else {
        zone = new Zone(logs.size(), chl, die, plane, block, 0);
    };
    Log* log = new Log(ssd, zone, reverse, start_chl);
    logs.push_back(log);
    return logs.size() - 1;
}

int NexFS::createLog_bw_aware(SSD* ssd, int num_channels, int die, int plane, int block, int prio) {
    std::unique_lock<std::shared_timed_mutex> lock(logCreateLock);

    // Select least-loaded channels
    std::vector<int> selected_channels = select_least_loaded_channels(num_channels);

    if (selected_channels.empty() || selected_channels.size() != (size_t)num_channels) {
        printf("WARNING: BW-aware channel selection failed, falling back to round-robin\n");
        // Fallback: use regular createLog
        Zone* zone;
        if (_config->baseline_name == "ground_truth" || _config->baseline_name == "pretrained" ||
            _config->baseline_name == "prediction" || _config->baseline_name == "prediction_nobw" ||
            _config->baseline_name == "prediction_noiso" || _config->baseline_name == "prediction_noow" ||
            _config->baseline_name == "prediction_nosz" || _config->baseline_name == "drifted") {
            zone = new Zone(logs.size(), num_channels, die, plane, block, prio);
        } else {
            zone = new Zone(logs.size(), num_channels, die, plane, block, 0);
        }
        Log* log = new Log(ssd, zone);
        logs.push_back(log);
        return logs.size() - 1;
    }

    // Create zone with specific priority
    Zone* zone;
    if (_config->baseline_name == "ground_truth" || _config->baseline_name == "pretrained" ||
        _config->baseline_name == "prediction" || _config->baseline_name == "prediction_nobw" ||
        _config->baseline_name == "prediction_noiso" || _config->baseline_name == "prediction_noow" ||
        _config->baseline_name == "prediction_nosz" || _config->baseline_name == "drifted") {
        zone = new Zone(logs.size(), num_channels, die, plane, block, prio);
    } else {
        zone = new Zone(logs.size(), num_channels, die, plane, block, 0);
    }

    // Register zone to specific channels (bandwidth-aware)
    bool success = ssd->register_zone_specific_channels(zone, selected_channels);

    if (!success) {
        printf("ERROR: Failed to register zone with specific channels, using fallback\n");
        delete zone;
        // Fallback to regular allocation
        if (_config->baseline_name == "ground_truth" || _config->baseline_name == "pretrained" ||
            _config->baseline_name == "prediction" || _config->baseline_name == "prediction_nobw" ||
            _config->baseline_name == "prediction_noiso" || _config->baseline_name == "prediction_noow" ||
            _config->baseline_name == "prediction_nosz" || _config->baseline_name == "drifted") {
            zone = new Zone(logs.size(), num_channels, die, plane, block, prio);
        } else {
            zone = new Zone(logs.size(), num_channels, die, plane, block, 0);
        }
        Log* log = new Log(ssd, zone);
        logs.push_back(log);
        return logs.size() - 1;
    }

    // Create log
    Log* log = new Log(ssd, zone);
    logs.push_back(log);

    int log_id = logs.size() - 1;
    // printf("BW-AWARE: Created log %d with %d channels on specific channels\n",
    //        log_id, num_channels);

    return log_id;
}

int NexFS::appendtoLog(int logId, char* buffer, int size, int uid) {
    logCreateLock.lock_shared();
    if (logId < 0 || ((unsigned int)logId >= logs.size())) {
        LOG_PRINT_ERROR("Invalid log id in append to log." << logId);
        logCreateLock.unlock_shared();
        return -1;
    }
    if (logs[logId] == nullptr) {
        logCreateLock.unlock_shared();
        return -1;
    }
    logCreateLock.unlock_shared();
    return logs[logId]->appendtoLog(buffer, size, uid);
}

bool NexFS::readfromLog(int logId, char* buffer, int size, int offset, int uid, bool regenerated) {
    logCreateLock.lock_shared();
    if (logId < 0 || ((unsigned int)logId >= logs.size())) {
        LOG_PRINT_ERROR("Invalid log id in read from log."  << logId);
        exit(1);
    }
    if (logs[logId] == nullptr) {
        logCreateLock.unlock_shared();
        return false;
    }
    logCreateLock.unlock_shared();
    return logs[logId]->readfromLog(buffer, size, offset, uid, regenerated);
}

int getLogFreeSize(int logId) {
    logCreateLock.lock_shared();
    if (logId < 0 || ((unsigned int)logId >= logs.size())) {
        LOG_PRINT_ERROR("Invalid log id in get log free size."  << logId);
        return -1;
    }
    if (logs[logId] == nullptr) {
        logCreateLock.unlock_shared();
        return 0;
    }
    logCreateLock.unlock_shared();
    return logs[logId]->getFreeSize();
}

#endif