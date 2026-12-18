#ifndef FILE_IO_STATS_HPP
#define FILE_IO_STATS_HPP

#include <vector>
#include <deque>
#include <unordered_map>
#include <shared_mutex>
#include <cmath>
#include <fstream>
#include <chrono>
#include <atomic>
#include <utility>

namespace NexFS {

// Forward declarations
long long public_get_current_time_microseconds();
inline void finalize_lifetime_bandwidth(int inode_id);

// Forward declarations for inode->filename mapping (defined in filesystem.hpp)
extern std::vector<int> all_inodes;
extern std::vector<std::string> all_filenames;
extern std::shared_timed_mutex inode_map_lock;

/**
 * Per-file I/O statistics collected for *every* baseline during NexFS runs.
 * Emits the 14 ML input features + 4 ML output labels expected by NexAgent.
 */
struct FileIOStatistics {
    int inode_id;

    // Timing
    long long first_open_time;           // Timestamp of first open
    long long first_eviction_time;       // Timestamp of first page eviction (0 if not yet evicted)
    std::atomic<bool> first_eviction_occurred;  // Flag to track first eviction

    // Pre-eviction statistics (computed at first eviction, also usable post-mortem)
    double avg_iops;                     // Combined IOPS (legacy)
    double avg_io_size;                  // Combined avg IO size (legacy)
    double avg_read_iops;                // Reads / second over active window
    double avg_write_iops;               // Writes / second over active window
    double avg_read_io_size;             // Mean read size in bytes
    double avg_write_io_size;            // Mean write size in bytes
    double offset_entropy;               // Entropy of read/write offsets
    double read_write_ratio;             // % of read requests in total
    int max_concurrent_access;           // Max processes accessing file simultaneously
    double avg_open_duration;            // Average time when file is opened (us)
    int readahead_size;                  // Size from readahead() if exists (-1 if none)
    int fallocate_size;                  // Size from fallocate() if exists (-1 if none)
    double sync_async_ratio;             // % of sync I/O calls (fsync relative to writes)
    double fsync_frequency;              // fsync calls per second
    double fstat_frequency;              // fstat calls per second

    // New flag bitfields (match nexzns/parsing/strace.py encoding)
    std::atomic<int> open_flags;         // ORed openat flags seen on this inode
    std::atomic<int> fadvise_flags;      // ORed fadvise advice bitmask

    // Raw counters for computing stats (pre-eviction)
    std::atomic<int> total_read_ops;
    std::atomic<int> total_write_ops;
    std::atomic<long long> total_read_bytes;
    std::atomic<long long> total_write_bytes;
    std::vector<int> access_offsets;     // For entropy calculation
    std::mutex offsets_lock;             // Protect access_offsets vector
    std::atomic<int> fsync_count;
    std::atomic<int> fstat_count;
    std::atomic<int> current_open_count;              // Current processes with file open
    std::atomic<int> peak_open_count;                 // Peak concurrent opens
    std::vector<long long> open_durations;  // Duration of each open session
    std::mutex open_durations_lock;
    std::unordered_map<int, long long> open_start_times;  // tid -> open start time
    std::mutex open_times_lock;

    // Post-eviction / lifetime statistics
    double lifetime_bandwidth_demand;    // Average BW during active times (MB/s)
    std::atomic<long long> total_active_time_us;      // Total time file was active
    std::atomic<long long> last_activity_time;        // Last I/O operation timestamp

    // Post-eviction counters (for lifetime bandwidth)
    std::atomic<long long> post_eviction_bytes;
    std::atomic<long long> post_eviction_start_time;

    // Overwrite tracking (driven by Log::make_invalid -> log_reverse_mapping)
    std::atomic<long long> overwritten_pages;         // Total 4KB pages invalidated after rewrite
    double overwrite_ratio;              // overwritten_pages / total_write_ops (approx)

    // Rolling 1-second window for peak bandwidth
    // Stores (timestamp_us, bytes) events; bw_window_bytes = running sum
    std::deque<std::pair<long long, long long>> bw_window;
    std::mutex bw_window_lock;
    std::atomic<long long> bw_window_bytes;           // Running byte sum inside current 1s window
    std::atomic<long long> peak_bw_bytes_in_1s;       // Max bytes observed in any 1s window
    double peak_bandwidth_1s;            // Finalised peak BW (bytes/s)

    FileIOStatistics(int inode) : inode_id(inode) {
        first_open_time = 0;
        first_eviction_time = 0;
        first_eviction_occurred = false;
        avg_iops = 0;
        avg_io_size = 0;
        avg_read_iops = 0;
        avg_write_iops = 0;
        avg_read_io_size = 0;
        avg_write_io_size = 0;
        offset_entropy = 0;
        read_write_ratio = 0;
        max_concurrent_access = 0;
        avg_open_duration = 0;
        readahead_size = -1;
        fallocate_size = -1;
        sync_async_ratio = 0;
        fsync_frequency = 0;
        fstat_frequency = 0;
        open_flags = 0;
        fadvise_flags = 0;
        total_read_ops = 0;
        total_write_ops = 0;
        total_read_bytes = 0;
        total_write_bytes = 0;
        fsync_count = 0;
        fstat_count = 0;
        current_open_count = 0;
        peak_open_count = 0;
        lifetime_bandwidth_demand = 0;
        total_active_time_us = 0;
        last_activity_time = 0;
        post_eviction_bytes = 0;
        post_eviction_start_time = 0;
        overwritten_pages = 0;
        overwrite_ratio = 0;
        bw_window_bytes = 0;
        peak_bw_bytes_in_1s = 0;
        peak_bandwidth_1s = 0;
    }
};

// Global map: inode_id -> FileIOStatistics
extern std::unordered_map<int, FileIOStatistics*> file_io_stats;
extern std::shared_timed_mutex file_io_stats_lock;

/**
 * Get or create FileIOStatistics for an inode
 */
inline FileIOStatistics* get_or_create_file_stats(int inode_id) {
    // First try read lock
    file_io_stats_lock.lock_shared();
    auto it = file_io_stats.find(inode_id);
    if (it != file_io_stats.end()) {
        FileIOStatistics* stats = it->second;
        file_io_stats_lock.unlock_shared();
        return stats;
    }
    file_io_stats_lock.unlock_shared();

    // Need to create - use write lock
    file_io_stats_lock.lock();
    // Double-check after acquiring write lock
    it = file_io_stats.find(inode_id);
    if (it != file_io_stats.end()) {
        FileIOStatistics* stats = it->second;
        file_io_stats_lock.unlock();
        return stats;
    }
    FileIOStatistics* stats = new FileIOStatistics(inode_id);
    file_io_stats[inode_id] = stats;
    file_io_stats_lock.unlock();
    return stats;
}

/**
 * Calculate entropy of access offsets (bucketed by 4KB pages)
 */
inline double calculate_offset_entropy(const std::vector<int>& offsets) {
    if (offsets.empty()) return 0.0;

    std::unordered_map<int, int> freq;
    for (int offset : offsets) {
        // Bucket offsets into 4KB pages
        int bucket = offset / 4096;
        freq[bucket]++;
    }

    double entropy = 0.0;
    double n = offsets.size();
    for (auto& kv : freq) {
        double p = kv.second / n;
        if (p > 0) entropy -= p * log2(p);
    }
    return entropy;
}

/**
 * Feed a (timestamp, bytes) event into the rolling 1-second peak-BW tracker.
 * Evicts events older than 1s, updates running sum, refreshes peak.
 */
inline void push_bw_event(FileIOStatistics* stats, long long now_us, long long bytes) {
    std::lock_guard<std::mutex> lock(stats->bw_window_lock);
    stats->bw_window.emplace_back(now_us, bytes);
    long long running = stats->bw_window_bytes.load() + bytes;
    long long cutoff = now_us - 1000000;  // 1 second window
    while (!stats->bw_window.empty() && stats->bw_window.front().first < cutoff) {
        running -= stats->bw_window.front().second;
        stats->bw_window.pop_front();
    }
    stats->bw_window_bytes.store(running);
    long long peak = stats->peak_bw_bytes_in_1s.load();
    while (running > peak &&
           !stats->peak_bw_bytes_in_1s.compare_exchange_weak(peak, running)) {
        // retry
    }
}

/**
 * Update stats on read operation
 */
inline void update_file_stats_on_read(int inode_id, int size, int offset) {
    FileIOStatistics* stats = get_or_create_file_stats(inode_id);

    // Counters run for the entire file lifetime so every baseline collects
    // full 14-feature telemetry regardless of eviction state.
    stats->total_read_ops++;
    stats->total_read_bytes += size;
    {
        std::lock_guard<std::mutex> lock(stats->offsets_lock);
        stats->access_offsets.push_back(offset);
    }

    // Update activity time and peak-BW window
    long long now = public_get_current_time_microseconds();
    long long last = stats->last_activity_time.load();
    if (last > 0 && (now - last) < 1000000) {  // Within 1 second = active
        stats->total_active_time_us += (now - last);
    }
    stats->last_activity_time = now;
    push_bw_event(stats, now, size);
}

/**
 * Update stats on write operation
 */
inline void update_file_stats_on_write(int inode_id, int size, int offset) {
    FileIOStatistics* stats = get_or_create_file_stats(inode_id);

    stats->total_write_ops++;
    stats->total_write_bytes += size;
    {
        std::lock_guard<std::mutex> lock(stats->offsets_lock);
        stats->access_offsets.push_back(offset);
    }

    long long now = public_get_current_time_microseconds();
    long long last = stats->last_activity_time.load();
    if (last > 0 && (now - last) < 1000000) {
        stats->total_active_time_us += (now - last);
    }
    stats->last_activity_time = now;
    push_bw_event(stats, now, size);
}

/**
 * Update stats on open operation. `open_flags` is the bitfield replayed
 * from the nexzns parser (encoded with syscall_filter.json ordering).
 * If now_us is 0 the current time is queried internally.
 */
inline void update_file_stats_on_open(int inode_id, int flags = 0, long long now_us = 0, int tid = 0) {
    FileIOStatistics* stats = get_or_create_file_stats(inode_id);
    long long now = now_us ? now_us : public_get_current_time_microseconds();

    if (stats->first_open_time == 0) {
        stats->first_open_time = now;
    }

    // OR-accumulate flag bits across opens of the same inode.
    if (flags != 0) {
        int prev = stats->open_flags.load();
        int next;
        do {
            next = prev | flags;
        } while (!stats->open_flags.compare_exchange_weak(prev, next));
    }

    int count = stats->current_open_count.fetch_add(1) + 1;
    int peak = stats->peak_open_count.load();
    while (count > peak && !stats->peak_open_count.compare_exchange_weak(peak, count)) {
        // Retry until successful
    }

    // Track open start time for this "thread"
    {
        std::lock_guard<std::mutex> lock(stats->open_times_lock);
        stats->open_start_times[tid] = now;
    }
}

/**
 * Update stats on fadvise operation. `advice` is the bitfield encoded by
 * nexzns/parsing/strace.py (sum of 2**index_in_linux_fadvise_flags).
 */
inline void update_file_stats_on_fadvise(int inode_id, int advice) {
    FileIOStatistics* stats = get_or_create_file_stats(inode_id);
    int prev = stats->fadvise_flags.load();
    int next;
    do {
        next = prev | advice;
    } while (!stats->fadvise_flags.compare_exchange_weak(prev, next));
}

/**
 * Called when Log::make_invalid evicts a 16KB page that previously belonged
 * to `inode_id` — i.e. the file overwrote one of its own pages.
 */
inline void update_file_stats_on_overwrite(int inode_id) {
    FileIOStatistics* stats = get_or_create_file_stats(inode_id);
    stats->overwritten_pages++;
}

/**
 * Update stats on close operation
 */
inline void update_file_stats_on_close(int inode_id, int tid = 0) {
    FileIOStatistics* stats = get_or_create_file_stats(inode_id);
    long long now = public_get_current_time_microseconds();

    stats->current_open_count--;

    // Calculate open duration
    {
        std::lock_guard<std::mutex> lock(stats->open_times_lock);
        auto it = stats->open_start_times.find(tid);
        if (it != stats->open_start_times.end()) {
            long long duration = now - it->second;
            stats->open_start_times.erase(it);
            {
                std::lock_guard<std::mutex> lock2(stats->open_durations_lock);
                stats->open_durations.push_back(duration);
            }
        }
    }

    // Finalize lifetime bandwidth if file fully closed
    if (stats->current_open_count.load() == 0 && stats->first_eviction_occurred.load()) {
        finalize_lifetime_bandwidth(inode_id);
    }
}

/**
 * Update stats on fsync operation
 */
inline void update_file_stats_on_fsync(int inode_id) {
    FileIOStatistics* stats = get_or_create_file_stats(inode_id);
    if (!stats->first_eviction_occurred.load()) {
        stats->fsync_count++;
    }
}

/**
 * Update stats on fstat operation
 */
inline void update_file_stats_on_fstat(int inode_id) {
    FileIOStatistics* stats = get_or_create_file_stats(inode_id);
    if (!stats->first_eviction_occurred.load()) {
        stats->fstat_count++;
    }
}

/**
 * Update stats on readahead operation
 */
inline void update_file_stats_on_readahead(int inode_id, int size) {
    FileIOStatistics* stats = get_or_create_file_stats(inode_id);
    if (!stats->first_eviction_occurred.load()) {
        stats->readahead_size = size;
    }
}

/**
 * Update stats on fallocate operation
 */
inline void update_file_stats_on_fallocate(int inode_id, int size) {
    FileIOStatistics* stats = get_or_create_file_stats(inode_id);
    if (!stats->first_eviction_occurred.load()) {
        stats->fallocate_size = size;
    }
}

/**
 * Finalize pre-eviction statistics (called at first eviction)
 */
inline void finalize_pre_eviction_stats(int inode_id) {
    file_io_stats_lock.lock_shared();
    auto it = file_io_stats.find(inode_id);
    if (it == file_io_stats.end()) {
        file_io_stats_lock.unlock_shared();
        return;
    }
    FileIOStatistics* stats = it->second;
    file_io_stats_lock.unlock_shared();

    long long duration_us = stats->first_eviction_time - stats->first_open_time;
    double duration_sec = duration_us / 1000000.0;

    // Average IOPS (combined + split per R/W)
    int r_ops = stats->total_read_ops.load();
    int w_ops = stats->total_write_ops.load();
    int total_ops = r_ops + w_ops;
    stats->avg_iops = (duration_sec > 0) ? total_ops / duration_sec : 0;
    stats->avg_read_iops = (duration_sec > 0) ? r_ops / duration_sec : 0;
    stats->avg_write_iops = (duration_sec > 0) ? w_ops / duration_sec : 0;

    // Average IO size (combined + split per R/W)
    long long r_bytes = stats->total_read_bytes.load();
    long long w_bytes = stats->total_write_bytes.load();
    long long total_bytes = r_bytes + w_bytes;
    stats->avg_io_size = (total_ops > 0) ? (double)total_bytes / total_ops : 0;
    stats->avg_read_io_size = (r_ops > 0) ? (double)r_bytes / r_ops : 0;
    stats->avg_write_io_size = (w_ops > 0) ? (double)w_bytes / w_ops : 0;

    // Offset entropy
    {
        std::lock_guard<std::mutex> lock(stats->offsets_lock);
        stats->offset_entropy = calculate_offset_entropy(stats->access_offsets);
    }

    // Read/Write ratio (% of reads)
    stats->read_write_ratio = (total_ops > 0) ?
        (double)stats->total_read_ops.load() / total_ops * 100.0 : 0;

    // Max concurrent access
    stats->max_concurrent_access = stats->peak_open_count.load();

    // Average open duration
    {
        std::lock_guard<std::mutex> lock(stats->open_durations_lock);
        if (!stats->open_durations.empty()) {
            long long sum = 0;
            for (auto d : stats->open_durations) sum += d;
            stats->avg_open_duration = (double)sum / stats->open_durations.size();
        }
    }

    // fsync/fstat frequency (per second)
    stats->fsync_frequency = (duration_sec > 0) ? stats->fsync_count.load() / duration_sec : 0;
    stats->fstat_frequency = (duration_sec > 0) ? stats->fstat_count.load() / duration_sec : 0;

    // Sync/Async ratio - fsync count relative to write ops
    int write_ops = stats->total_write_ops.load();
    stats->sync_async_ratio = (write_ops > 0) ?
        (double)stats->fsync_count.load() / write_ops * 100.0 : 0;

    // Initialize post-eviction tracking
    stats->post_eviction_start_time = stats->first_eviction_time;
    stats->post_eviction_bytes = 0;

    printf("FILE_IO_STATS: Finalized pre-eviction stats for inode %d: "
           "rIOPS=%.2f, wIOPS=%.2f, rSize=%.0f, wSize=%.0f, Entropy=%.2f, R/W=%.1f%%, MaxConc=%d\n",
           inode_id, stats->avg_read_iops, stats->avg_write_iops,
           stats->avg_read_io_size, stats->avg_write_io_size, stats->offset_entropy,
           stats->read_write_ratio, stats->max_concurrent_access);
}

/**
 * Finalize lifetime bandwidth calculation + peak_bandwidth_1s + overwrite_ratio.
 * Safe to call multiple times (last call wins).
 */
inline void finalize_lifetime_bandwidth(int inode_id) {
    file_io_stats_lock.lock_shared();
    auto it = file_io_stats.find(inode_id);
    if (it == file_io_stats.end()) {
        file_io_stats_lock.unlock_shared();
        return;
    }
    FileIOStatistics* stats = it->second;
    file_io_stats_lock.unlock_shared();

    long long active_time = stats->total_active_time_us.load();
    if (active_time > 0) {
        // Include both pre and post eviction bytes
        long long total_bytes = stats->total_read_bytes.load() + stats->total_write_bytes.load() +
                               stats->post_eviction_bytes.load();
        double mb = total_bytes / (1024.0 * 1024.0);
        double seconds = active_time / 1000000.0;
        stats->lifetime_bandwidth_demand = mb / seconds;
    }

    // Peak bandwidth in any 1-second window (bytes/sec).
    // peak_bw_bytes_in_1s is the max bytes ever held in a 1-second slice of
    // the rolling window, which divided by 1s directly gives bytes/sec.
    stats->peak_bandwidth_1s = (double) stats->peak_bw_bytes_in_1s.load();

    // Overwrite ratio: fraction of written pages that were later invalidated
    // by a subsequent write to the same logical offset.
    long long overwritten = stats->overwritten_pages.load();
    long long w_bytes = stats->total_write_bytes.load();
    // overwritten_pages counts 16KB flash pages (Log::make_invalid works on
    // ZONE_PAGE_SIZE log offsets), so the denominator must use 16KB pages too.
    // (Was /4096, which capped a fully-overwritten file at 0.25.)
    long long w_pages = w_bytes / 16384;
    if (w_pages > 0) {
        double ratio = (double)overwritten / (double)w_pages;
        if (ratio > 1.0) ratio = 1.0;
        stats->overwrite_ratio = ratio;
    } else {
        stats->overwrite_ratio = 0.0;
    }
}

/**
 * Lookup filename (filehash) by inode_id
 */
inline std::string get_filename_for_inode(int inode_id) {
    inode_map_lock.lock_shared();
    for (size_t i = 0; i < all_inodes.size(); i++) {
        if (all_inodes[i] == inode_id) {
            std::string filename = all_filenames[i];
            inode_map_lock.unlock_shared();
            return filename;
        }
    }
    inode_map_lock.unlock_shared();
    return "";  // Not found
}

/**
 * If `finalize_pre_eviction_stats` was never triggered for a file (no
 * eviction occurred during the run) compute the 14-feature summary from
 * whatever counters we accumulated so every row still has usable features.
 */
inline void finalize_stats_from_counters(FileIOStatistics* stats) {
    long long end_time = stats->last_activity_time.load();
    if (end_time == 0) end_time = public_get_current_time_microseconds();
    long long duration_us = (stats->first_open_time > 0) ?
        (end_time - stats->first_open_time) : 0;
    double duration_sec = duration_us / 1000000.0;

    int r_ops = stats->total_read_ops.load();
    int w_ops = stats->total_write_ops.load();
    int total_ops = r_ops + w_ops;
    long long r_bytes = stats->total_read_bytes.load();
    long long w_bytes = stats->total_write_bytes.load();
    long long total_bytes = r_bytes + w_bytes;

    if (stats->avg_iops == 0 && duration_sec > 0) {
        stats->avg_iops = total_ops / duration_sec;
    }
    if (stats->avg_read_iops == 0 && duration_sec > 0) {
        stats->avg_read_iops = r_ops / duration_sec;
    }
    if (stats->avg_write_iops == 0 && duration_sec > 0) {
        stats->avg_write_iops = w_ops / duration_sec;
    }
    if (stats->avg_io_size == 0 && total_ops > 0) {
        stats->avg_io_size = (double)total_bytes / total_ops;
    }
    if (stats->avg_read_io_size == 0 && r_ops > 0) {
        stats->avg_read_io_size = (double)r_bytes / r_ops;
    }
    if (stats->avg_write_io_size == 0 && w_ops > 0) {
        stats->avg_write_io_size = (double)w_bytes / w_ops;
    }
    if (stats->offset_entropy == 0) {
        std::lock_guard<std::mutex> lock(stats->offsets_lock);
        stats->offset_entropy = calculate_offset_entropy(stats->access_offsets);
    }
    if (stats->read_write_ratio == 0 && total_ops > 0) {
        stats->read_write_ratio = (double)r_ops / total_ops * 100.0;
    }
    if (stats->max_concurrent_access == 0) {
        stats->max_concurrent_access = stats->peak_open_count.load();
    }
    if (stats->avg_open_duration == 0) {
        std::lock_guard<std::mutex> lock(stats->open_durations_lock);
        if (!stats->open_durations.empty()) {
            long long sum = 0;
            for (auto d : stats->open_durations) sum += d;
            stats->avg_open_duration = (double)sum / stats->open_durations.size();
        }
    }
    if (stats->fsync_frequency == 0 && duration_sec > 0) {
        stats->fsync_frequency = stats->fsync_count.load() / duration_sec;
    }
    if (stats->fstat_frequency == 0 && duration_sec > 0) {
        stats->fstat_frequency = stats->fstat_count.load() / duration_sec;
    }
}

/**
 * Dump all file I/O statistics to CSV file.
 *
 * Column order matches the plan's 14 ML inputs + 4 ML outputs + bookkeeping
 * so the nexzns dataset builder can consume this CSV directly.
 */
inline void dump_file_io_statistics(const std::string& filename) {
    std::ofstream outfile(filename);
    if (!outfile.is_open()) {
        printf("ERROR: Could not open file %s for writing\n", filename.c_str());
        return;
    }

    // Write CSV header -- 14 inputs, 4 outputs, bookkeeping
    outfile << "inode_id,filehash,"
            // 14 ML inputs
            << "avg_read_iops,avg_write_iops,avg_read_io_size,avg_write_io_size,"
            << "offset_entropy,read_write_ratio,max_concurrent_accesses,avg_open_time,"
            << "avg_readahead_size,max_fallocate_size,fadvise_flags,open_flags,"
            << "fsync_frequency,fstat_frequency,"
            // 4 ML outputs
            << "lifetime_bandwidth_demand,peak_bandwidth_1s,total_write_bytes,overwrite_ratio,"
            // Bookkeeping
            << "total_read_ops,total_write_ops,total_read_bytes,total_active_time_us,"
            << "first_open_time\n";

    file_io_stats_lock.lock_shared();
    int count = 0;
    for (auto& kv : file_io_stats) {
        FileIOStatistics* stats = kv.second;
        // Dump every file that was ever opened, not just evicted ones.
        if (stats->first_open_time == 0 && stats->total_read_ops.load() == 0 &&
            stats->total_write_ops.load() == 0) {
            continue;
        }
        finalize_stats_from_counters(stats);
        finalize_lifetime_bandwidth(stats->inode_id);
        std::string filehash = get_filename_for_inode(stats->inode_id);
        outfile << stats->inode_id << ","
                << filehash << ","
                // 14 inputs
                << stats->avg_read_iops << ","
                << stats->avg_write_iops << ","
                << stats->avg_read_io_size << ","
                << stats->avg_write_io_size << ","
                << stats->offset_entropy << ","
                << stats->read_write_ratio << ","
                << stats->max_concurrent_access << ","
                << stats->avg_open_duration << ","
                << stats->readahead_size << ","
                << stats->fallocate_size << ","
                << stats->fadvise_flags.load() << ","
                << stats->open_flags.load() << ","
                << stats->fsync_frequency << ","
                << stats->fstat_frequency << ","
                // 4 outputs
                << stats->lifetime_bandwidth_demand << ","
                << stats->peak_bandwidth_1s << ","
                << stats->total_write_bytes.load() << ","
                << stats->overwrite_ratio << ","
                // bookkeeping
                << stats->total_read_ops.load() << ","
                << stats->total_write_ops.load() << ","
                << stats->total_read_bytes.load() << ","
                << stats->total_active_time_us.load() << ","
                << stats->first_open_time << "\n";
        count++;
    }
    file_io_stats_lock.unlock_shared();
    outfile.close();

    printf("FILE_IO_STATS: Dumped %d file I/O statistics to %s\n", count, filename.c_str());
}

}  // namespace NexFS

#endif  // FILE_IO_STATS_HPP
