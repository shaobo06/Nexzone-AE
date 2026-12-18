#ifndef ALLOCATIONSCHEME_HPP
#define ALLOCATIONSCHEME_HPP


#include <include/zone/zone.hpp>
#include <include/zonepool.hpp>
#include <include/log.hpp>
#include <include/experiment_config.hpp>
#include <shared_mutex>
#include <chrono>
#include <random>
#include <deque>
#include <unordered_set>
#include <cmath>
#include <mutex>


static thread_local std::mt19937 tl_rng(std::random_device{}());

// Global allocation serialization lock (defined in pagecache.hpp). The
// misprediction scan takes it around zone creation / redirect so it never
// races the write path on the unreserved global `logs` vector.
extern std::mutex writeCallbackLock;

namespace NexFS {
    class IOPofile;
    int createLog(SSD* ssd, Zone* zone);
    int createLog(SSD* ssd, int chl, int die, int plane, int block, int prio);
    int createLog(SSD* ssd, int chl, int die, int plane, int block, int prio, bool reverse, int start_chl);
    void setLogOffset(int logId, int offset);
    std::vector<int> partial_full_blocks;
    std::mutex partial_full_blocks_lock;

    // Canonical eZNS (Model C — aux-zone promotion) tuning constants.
    // Baseline eZNS zones are created at the same geometry as large_zone so the
    // comparison is apples-to-apples. When a baseline zone's write queue depth
    // crosses EZNS_WRITE_QD_HIGH_WATERM, the allocator diverts the inode to a
    // freshly created "fat" auxiliary zone whose channel width is
    // LARGE_ZONE_CHL * EZNS_HARVEST_MULTIPLIER. The aux zone drains naturally
    // via GC when full, returning its channels to the SSD pool.
    // Tuning constant: baseline zone's write queue depth at which we promote
    // writes to a fat aux (harvest) zone. Lower = more aggressive harvesting,
    // more aux zones, higher GC overhead. Higher = harvest rarely fires.
    // Per the plan's follow-up tuning step, this is swept on tpcc / ycsb-b.
    static const int EZNS_WRITE_QD_HIGH_WATERM = 16;
    static const int EZNS_HARVEST_MULTIPLIER = 2;

    // eZNS "spares" are a FINITE pool (paper §4.4): overdrive borrows from a
    // bounded set of aux zones and returns them for reuse, rather than creating
    // unbounded new fat zones. This bounded reuse pool is the lightweight
    // stand-in for reclaim — without it, a write-heavy workload (auctionmark)
    // floods the device with aux zones, exhausts the simulated capacity, GC
    // can't reclaim, and the replay/IO threads deadlock. A live aux zone is
    // reused until it is GC'd; only then is its slot refilled, so at most
    // EZNS_MAX_AUX aux zones per category are live at once.
    static const int EZNS_MAX_AUX = 8;
    static int ezns_aux_pool[3][EZNS_MAX_AUX] = {
        {-1, -1, -1, -1, -1, -1, -1, -1},
        {-1, -1, -1, -1, -1, -1, -1, -1},
        {-1, -1, -1, -1, -1, -1, -1, -1},
    };
    static int ezns_aux_rr[3] = {0, 0, 0};

    void give_partial_full_block_to_allocscheme(int logId) {
        printf("give partial full block to allocscheme %d\n", logId);
        std::lock_guard<std::mutex> lock(partial_full_blocks_lock);
        partial_full_blocks.push_back(logId);
    };

    std::vector<Log*>* getLogs();

    std::shared_timed_mutex readlog_lock;
    
    int round_robin_read_ptr = 0;
    int readlogID[32];  // 2 layers of 16 zones for large_zone/znsplus/biza
    int cur_readid = 0;

    // Collocation static channel partition helper. Returns the [lo, lo+width)
    // channel range assigned to a category. When colloc_partition is on, the
    // latency workload (category 1) owns channels [0, channel_lat) and the
    // bandwidth workload (category 2) owns [channel_lat, channel_lat+channel_bw).
    // Falls back to the full device [0,16) when partitioning is off or the
    // requested split would overflow 16 channels.
    inline void colloc_chl_range(int category, int& lo, int& width) {
        int lat = (_config->channel_lat > 0) ? _config->channel_lat : 8;
        int bw  = (_config->channel_bw  > 0) ? _config->channel_bw  : 8;
        if (!_config->colloc_partition || lat + bw > 16) { lo = 0; width = 16; return; }
        if (category == 1) { lo = 0;   width = lat; }   // latency workload
        else               { lo = lat; width = bw;  }   // bandwidth workload
    }

    void createReadZone() {
        readlog_lock.lock();
        if (_config->baseline_name == "perfect_prediction") {
            // Single zone covering all 16 channels and 4 dies for reads
            NexFS::readlogID[0] = NexFS::createLog(_ssd, 16, 4, 1, LEARNING_LARGE_ZONE_BLOCK, 1);
            setLogOffset(readlogID[0], -1);
            printf("PERFECT_PREDICTION: Created read zone with 16 channels, 4 dies\n");
        } else if (_config->exec_type == 1) {
            // Collocation read zones.
            // Only prediction/ground_truth get iso_level=1 (prio=2 fast-path).
            // All other baselines (noiso, ezns, large_zone, etc.) get iso_level=0.
            int read_iso = (_config->baseline_name == "prediction" || _config->baseline_name == "ground_truth") ? 1 : 0;
            if (_config->colloc_partition) {
                // Partition mode: category 1 reads use readlogID[0..15] confined to
                // its channel range, category 2 uses readlogID[16..31] confined to
                // its range, so a workload's reads never touch the other's channels.
                int zw = _config->static_zone_chl > 0 ? _config->static_zone_chl : LARGE_ZONE_CHL;
                for (int cat = 1; cat <= 2; cat++) {
                    int lo, width; colloc_chl_range(cat, lo, width);
                    int base = (cat == 2) ? 16 : 0;
                    for (int i = 0; i < 16; i++) {
                        int start = lo + (zw * i) % width;
                        NexFS::readlogID[base + i] = NexFS::createLog(_ssd, zw, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK, read_iso, false, start);
                        setLogOffset(readlogID[base + i], -1);
                    }
                }
            } else {
                // Shared mode: 32 read zones across all 16 channels (original).
                for (int i = 0; i < 32; i++) {
                    NexFS::readlogID[i] = NexFS::createLog(_ssd, LARGE_ZONE_CHL, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK, read_iso);
                    setLogOffset(readlogID[i], -1);
                }
            }
        }
        else if (_config->baseline_name == "large_zone" || _config->baseline_name == "znsplus" || _config->baseline_name == "biza" || _config->baseline_name == "ezns") {
            // Create 32 read zones. Channel width follows static_zone_chl so the
            // zone-size trade-off applies to the read path too (default 2 = large_zone).
            int zw = _config->static_zone_chl > 0 ? _config->static_zone_chl : LARGE_ZONE_CHL;
            for (int i = 0; i < 32; i++) {
                NexFS::readlogID[i] = NexFS::createLog(_ssd, zw, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK, 1);
                setLogOffset(readlogID[i], -1);
            }
        } else if (_config->baseline_name == "small_zone") {
            // Throttled "no prediction" baseline: 32 narrow read zones,
            // each pinned to 1 channel × 1 die so reads are bottlenecked at
            // ~CHANNEL_MAX_BANDWIDTH MB/s per zone, matching the write path.
            for (int i = 0; i < 32; i++) {
                NexFS::readlogID[i] = NexFS::createLog(_ssd, SMALL_ZONE_CHL, SMALL_ZONE_DIE, SMALL_ZONE_PLANE, SMALL_ZONE_BLOCK, 1);
                setLogOffset(readlogID[i], -1);
            }
            printf("SMALL_ZONE: Created 32 narrow read zones (1 channel x 1 die)\n");
        } else {
            // For ground_truth, prediction, etc. - 4 zones (4 channels x 4 dies each) spreading across all 16 channels
            // Zone 0: channels 0-3, Zone 1: channels 4-7, Zone 2: channels 8-11, Zone 3: channels 12-15
            for (int i = 0; i < 4; i++) {
                NexFS::readlogID[i] = NexFS::createLog(_ssd, 4, 4, 1, LEARNING_LARGE_ZONE_BLOCK, 1);
                setLogOffset(readlogID[i], -1);
            }
            printf("PREDICTION/GROUND_TRUTH: Created 4 read zones (4 channels x 4 dies each)\n");
        }
        cur_readid = 0;
        readlog_lock.unlock();
    };

    PhyAddress onlineGetReadAddress(int ino) {
        // printf("get read address\n");
        if (_config->baseline_name == "perfect_prediction") {
            // Single zone with 16 channels, 4 dies
            int random_offset = tl_rng() % (16 * 4 * LEARNING_LARGE_ZONE_BLOCK);
            PhyAddress addr = {readlogID[0], random_offset};
            return addr;
        } else if (_config->baseline_name == "large_zone" || _config->baseline_name == "znsplus" || _config->baseline_name == "biza" || _config->baseline_name == "ezns") {
            int zw = _config->static_zone_chl > 0 ? _config->static_zone_chl : LARGE_ZONE_CHL;
            int random_offset = tl_rng() % (zw * LARGE_ZONE_DIE * LARGE_ZONE_BLOCK);
            if (_config->exec_type == 1 && _config->colloc_partition) {
                // Partitioned collocation: route this inode's reads to its
                // category's confined read-zone set (cat1: 0..15, cat2: 16..31).
                int base = (getInodeCategory(ino) == 2) ? 16 : 0;
                int readid = base + (ino % 16);
                PhyAddress addr = {readlogID[readid], random_offset};
                return addr;
            }
            int readid = ino % 32;  // 32 zones (2 layers of 16)
            PhyAddress addr = {readlogID[readid], random_offset};
            return addr;
        } else if (_config->baseline_name == "small_zone") {
            // Throttled baseline: 32 narrow zones (1 chl × 1 die).
            int readid = ino % 32;
            int random_offset = tl_rng() % (SMALL_ZONE_CHL * SMALL_ZONE_DIE * SMALL_ZONE_BLOCK);
            PhyAddress addr = {readlogID[readid], random_offset};
            return addr;
        } else if (_config->exec_type == 1) {
            // Collocation: 32 read zones across all 16 channels
            int readid = ino % 32;
            int random_offset = tl_rng() % (LARGE_ZONE_CHL * LARGE_ZONE_DIE * LARGE_ZONE_BLOCK);
            PhyAddress addr = {readlogID[readid], random_offset};
            return addr;
        } else {
            // For ground_truth, prediction, pretrained, drifted, etc. - 4 zones (4 channels x 4 dies each)
            int readid = ino % 4;  // Distribute across 4 read zones
            int random_offset = tl_rng() % (4 * 4 * LEARNING_LARGE_ZONE_BLOCK);
            PhyAddress addr = {readlogID[readid], random_offset};
            return addr;
        }
    };

    std::unordered_map<int, int> inode2category;
    std::shared_timed_mutex inode2category_lock;

    void setInodeCategory(int inodeid, int category) {
        // printf("set inode %d to category %d\n", inodeid, category);
        inode2category_lock.lock();
        inode2category[inodeid] = category;
        inode2category_lock.unlock();
    };
    
    int getInodeCategory(int inodeid) {
        inode2category_lock.lock_shared();
        if (inode2category.find(inodeid) != inode2category.end()) {
            int category = inode2category[inodeid];
            inode2category_lock.unlock_shared();
            // printf("get inode %d category %d\n", inodeid, category);
            return category;
        }
        inode2category_lock.unlock_shared();
        // printf("get inode %d category not found\n", inodeid);
        return 1;
    };

    // Per-channel bandwidth tracking for bandwidth-aware allocation
    const int TOTAL_NUM_CHANNELS = 16;
    const double CHANNEL_MAX_BANDWIDTH = 64.0;  // MB/s per channel (4 dies * 16 MB/s per die)

    // Bandwidth allocated on each channel across all logs
    std::vector<double> channel_allocated_bandwidth(TOTAL_NUM_CHANNELS, 0.0);
    std::shared_timed_mutex channel_bw_lock;

    /**
     * Calculate available bandwidth for a channel
     * @param channel_id - Channel ID (0-15)
     * @return Available bandwidth in MB/s
     */
    double get_channel_available_bandwidth(int channel_id) {
        channel_bw_lock.lock_shared();
        double allocated = channel_allocated_bandwidth[channel_id];
        channel_bw_lock.unlock_shared();
        return CHANNEL_MAX_BANDWIDTH - allocated;
    }

    /**
     * Select N channels with least allocated bandwidth
     * Returns actual channel IDs to use (potentially non-contiguous)
     *
     * @param num_channels - Number of channels to select
     * @return Vector of channel IDs sorted by load (least loaded first)
     */
    std::vector<int> select_least_loaded_channels(int num_channels) {
        channel_bw_lock.lock_shared();

        // Create pairs of (channel_id, allocated_bandwidth)
        std::vector<std::pair<int, double>> channel_loads;
        for (int i = 0; i < TOTAL_NUM_CHANNELS; i++) {
            channel_loads.push_back({i, channel_allocated_bandwidth[i]});
        }

        channel_bw_lock.unlock_shared();

        // Sort by allocated bandwidth (ascending - least loaded first)
        std::sort(channel_loads.begin(), channel_loads.end(),
                  [](const auto& a, const auto& b) { return a.second < b.second; });

        // Select the first num_channels
        std::vector<int> selected_channels;
        for (int i = 0; i < std::min(num_channels, TOTAL_NUM_CHANNELS); i++) {
            selected_channels.push_back(channel_loads[i].first);
        }

        // Debug: print selection with ALL channel loads
        printf("BW-AWARE CHANNEL SELECTION: Needed %d channels, selected: [", num_channels);
        for (size_t i = 0; i < selected_channels.size(); i++) {
            printf("%d", selected_channels[i]);
            if (i < selected_channels.size() - 1) printf(", ");
        }
        printf("]\n");

        // Print loads for selected channels (from sorted list)
        printf("  Selected channel loads: ");
        for (size_t i = 0; i < selected_channels.size(); i++) {
            int ch_id = channel_loads[i].first;
            double load = channel_loads[i].second;
            printf("Ch%d=%.2fMB/s ", ch_id, load);
        }
        printf("\n");

        // Print ALL channel current allocations in channel ID order
        printf("  ALL Channel allocations (in channel order): ");
        channel_bw_lock.lock_shared();
        for (int i = 0; i < TOTAL_NUM_CHANNELS; i++) {
            printf("Ch%d=%.2f ", i, channel_allocated_bandwidth[i]);
            if ((i + 1) % 8 == 0 && i < TOTAL_NUM_CHANNELS - 1) printf("\n                                           ");
        }
        channel_bw_lock.unlock_shared();
        printf("\n");

        // Print sorted order to show which are least loaded
        printf("  Channels sorted by load (least to most): ");
        for (int i = 0; i < std::min(16, TOTAL_NUM_CHANNELS); i++) {
            printf("Ch%d(%.2f) ", channel_loads[i].first, channel_loads[i].second);
            if ((i + 1) % 8 == 0 && i < TOTAL_NUM_CHANNELS - 1) printf("\n                                         ");
        }
        printf("\n");

        return selected_channels;
    }

    /**
     * Update channel bandwidth allocation when a log is created/modified
     * @param channel_ids - Channels used by the log
     * @param bandwidth_delta - Bandwidth to add (positive) or remove (negative)
     */
    void update_channel_bandwidth(const std::vector<int>& channel_ids, double bandwidth_delta) {
        if (channel_ids.empty()) return;

        // Distribute bandwidth evenly across all channels in the zone
        double per_channel_bw = bandwidth_delta / channel_ids.size();

        // printf("UPDATE_CHANNEL_BW: Total BW delta=%.2fMB/s, per-channel=%.2fMB/s, num_channels=%lu\n",
        //        bandwidth_delta, per_channel_bw, channel_ids.size());
        // printf("  Updating channels: [");
        // for (size_t i = 0; i < channel_ids.size(); i++) {
        //     printf("%d", channel_ids[i]);
        //     if (i < channel_ids.size() - 1) printf(", ");
        // }
        // printf("]\n");

        channel_bw_lock.lock();
        for (int chl_id : channel_ids) {
            if (chl_id >= 0 && chl_id < TOTAL_NUM_CHANNELS) {
                double old_bw = channel_allocated_bandwidth[chl_id];
                channel_allocated_bandwidth[chl_id] += per_channel_bw;
                // Prevent negative bandwidth
                if (channel_allocated_bandwidth[chl_id] < 0) {
                    channel_allocated_bandwidth[chl_id] = 0;
                }
                // printf("  Ch%d: %.2f -> %.2f MB/s\n", chl_id, old_bw, channel_allocated_bandwidth[chl_id]);
            }
        }
        channel_bw_lock.unlock();
    }

    /**
     * Select channels based on required bandwidth and leftover bandwidth.
     * Selects at least min_channels (default 4), adding more if needed to satisfy bandwidth.
     * If total available bandwidth across all channels is insufficient, selects all channels.
     *
     * @param required_bandwidth - Required bandwidth in MB/s
     * @param min_channels - Minimum number of channels to select (default 4)
     * @return Number of channels needed
     */
    int select_channels_for_bandwidth(double required_bandwidth, int min_channels = 4) {
        channel_bw_lock.lock_shared();

        // Create pairs of (channel_id, available_bandwidth) sorted by available bandwidth (descending)
        std::vector<std::pair<int, double>> channel_avail;
        double total_available = 0.0;
        for (int i = 0; i < TOTAL_NUM_CHANNELS; i++) {
            double avail = CHANNEL_MAX_BANDWIDTH - channel_allocated_bandwidth[i];
            if (avail < 0) avail = 0;
            channel_avail.push_back({i, avail});
            total_available += avail;
        }

        channel_bw_lock.unlock_shared();

        // If total available bandwidth is less than required, select all channels
        if (total_available < required_bandwidth) {
            // printf("BW-SELECT: Required %.2f MB/s > Total available %.2f MB/s, selecting all %d channels\n",
                //    required_bandwidth, total_available, TOTAL_NUM_CHANNELS);
            return TOTAL_NUM_CHANNELS;
        }

        // Sort by available bandwidth (descending - most available first)
        std::sort(channel_avail.begin(), channel_avail.end(),
                  [](const auto& a, const auto& b) { return a.second > b.second; });

        // Start with minimum channels and add more if needed
        int num_channels = min_channels;
        double accumulated_bandwidth = 0.0;

        // Calculate bandwidth from minimum channels
        for (int i = 0; i < min_channels && i < TOTAL_NUM_CHANNELS; i++) {
            accumulated_bandwidth += channel_avail[i].second;
        }

        // If minimum channels don't provide enough bandwidth, add more
        while (accumulated_bandwidth < required_bandwidth && num_channels < TOTAL_NUM_CHANNELS) {
            accumulated_bandwidth += channel_avail[num_channels].second;
            num_channels++;
        }

        // printf("BW-SELECT: Required %.2f MB/s, min_channels=%d, selected %d channels (accumulated %.2f MB/s)\n",
        //        required_bandwidth, min_channels, num_channels, accumulated_bandwidth);

        return num_channels;
    }

    class AllocationScheme {
    public:
        enum AllocationSchemeType {
            ROUND_ROBIN_SMALL_ZONE,
            ROUND_ROBIN_LARGE_ZONE,
            GROUND_TRUTH, //
            LEARNING,
            BIZA,
            eZNS,
            BIZA_eZNS,
            PRED_NO_SZ,
            PRED_NO_BW,
            PRED_NO_OW,
            PRED_NO_ISO,
            PERFECT_PREDICTION  // All files go to single zone with 16 channels, 4 dies, no GC
        };
        AllocationSchemeType type;
        // AllocationScheme() { type = AllocationSchemeType::ROUND_ROBIN_LARGE_ZONE; current_open_logid[1] = -1; };
        // We open enough zones to saturate the SSD bandwidth
        AllocationScheme(AllocationSchemeType type) : type(type) {
            // Allocate size 3 to support inode_category values 1 and 2 (index 0 unused)
            current_open_logid = new int*[3];
            round_robin_ptr = new int[3];
            for (int i = 0; i < 3; i++) {
                current_open_logid[i] = new int[64];  // Support 64 zones for BIZA (4 layers of 16: 2 per invalid ratio category)
                round_robin_ptr[i] = -1;
                for (int j = 0; j < 64; j++) {
                    current_open_logid[i][j] = -1;
                }
            }
            // Note: BIZA initialization is done lazily in allocate_biza() because
            // _ssd is not yet initialized when this constructor is called
        };
        void initialize_allocation_for_category(int category) {
            assert(category == 1 || category == 2);  // 1 = latency-critical, 2 = bandwidth-intensive
            if (type == BIZA || type == BIZA_eZNS) {
                // BIZA: Create 64 zones (4 layers of 16), 2 layers per invalid ratio category
                int biza_zone_block = LARGE_ZONE_BLOCK / 2;
                for (int i = 0; i < 64; i++) {
                    std::vector<int> dedicated_channels;
                    dedicated_channels.push_back((2 * i) % 16);
                    dedicated_channels.push_back((2 * i + 1) % 16);
                    int thislogid = allocate_zone_with_channels(category, dedicated_channels,
                                                               LARGE_ZONE_DIE, LARGE_ZONE_PLANE, biza_zone_block);
                    current_open_logid[category][i] = thislogid;

                    std::vector<Log*>* _logs = getLogs();
                    double invalid_ratio = (i < 32) ? 0 : 5;
                    (*_logs)[thislogid]->set_expected_invalid_ratio(invalid_ratio);
                }
                round_robin_ptr[category] = 0;
            } else if (type == ROUND_ROBIN_SMALL_ZONE) {
                for (int i = 0; i < 32; i++) {
                    std::vector<int> dedicated_channels;
                    dedicated_channels.push_back(i % 16);
                    int thislogid = allocate_zone_with_channels(category, dedicated_channels,
                                                               SMALL_ZONE_DIE, SMALL_ZONE_PLANE, SMALL_ZONE_BLOCK);
                    current_open_logid[category][i] = thislogid;
                }
                round_robin_ptr[category] = 0;
            } else if (type == ROUND_ROBIN_LARGE_ZONE
                       || type == eZNS
                       || type == PRED_NO_BW || type == PRED_NO_SZ) {
                // 32 zones, each spanning static_zone_chl consecutive channels
                // (default 2 = large_zone). In collocation-partition mode the
                // zones tile only this category's channel range [lo, lo+width);
                // otherwise they tile all 16 channels.
                int zw = _config->static_zone_chl > 0 ? _config->static_zone_chl : LARGE_ZONE_CHL;
                int lo, width; colloc_chl_range(category, lo, width);
                for (int i = 0; i < 32; i++) {
                    std::vector<int> dedicated_channels;
                    for (int c = 0; c < zw; c++)
                        dedicated_channels.push_back(lo + (zw * i + c) % width);
                    int thislogid = allocate_zone_with_channels(category, dedicated_channels,
                                                               LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK);
                    current_open_logid[category][i] = thislogid;
                }
                round_robin_ptr[category] = 0;
            }
        }
        ~AllocationScheme() {};
        // implement a zone pool here
        // an allocation cache for the inode to logid
        std::unordered_map<int, int> inode2logid;
        // for round robin allocation
        int** current_open_logid;
        int* round_robin_ptr;
        std::shared_timed_mutex current_openlog_lock;
        // rw lock for the inode2logid
        std::shared_timed_mutex inode2logid_lock;

        std::unordered_map<int, double> inode2bandwidth;  // Track per-file bandwidth
        std::unordered_map<int, bool> inode2bwallocated;
        std::shared_timed_mutex inode2metrics_lock;       // Thread safety

        // --- Misprediction handling (paper §3.3.1) state ---
        // Counters reported at end of run (grepped by the threshold-sweep driver).
        std::atomic<long long> mp_detected{0};          // deviation exceeded alpha (handler triggered)
        std::atomic<long long> mp_grow_count{0};        // demand crossed UP a tier → redirect wider
        std::atomic<long long> mp_shrink_count{0};      // demand crossed DOWN a tier → redirect narrower
        std::atomic<long long> mp_grow_failed{0};       // best-effort grow denied (finite spares full)
        std::atomic<long long> mp_oscillation_count{0}; // a file reversed adjustment direction
        std::unordered_map<int,double> mp_refbw;        // inode → reference provisioned BW (re-centered on trigger)
        std::unordered_map<int,int> mp_curbucket;       // inode → tier the file's zone is currently in
        std::unordered_map<int,int> mp_lastdir;         // inode → last adjust dir (+1 grow, -1 shrink)
        std::unordered_map<int,long long> mp_lastbytes; // inode → cumulative bytes at previous scan
        std::unordered_map<int,long long> mp_lastactive;// inode → cumulative active-time (us) at previous scan
        std::unordered_set<int> mp_adjusted;            // inodes adjusted ≥1 time
        std::unordered_set<int> mp_oscillated;          // inodes that reversed direction ≥1 time
        std::mutex mp_lock;                             // guards the maps/sets above

        // 4-tier zone pools for NexZNS bandwidth-driven allocation.
        // Tier 0 (2ch) matches large_zone exactly, so NexZNS is never worse
        // than large_zone for unpredicted or low-bandwidth files.
        // Tiers 1-3 add wider zones for high-bandwidth files.
        // Channel-slot budget: 64+16+16+16 = 112 (base 64 + 48 new).
        static const int GT_TIER_COUNT = 4;
        static const int GT_TIER0_ZONES = 32;  // 2ch each  → 64 channel-slots (= large_zone)
        static const int GT_TIER1_ZONES = 4;   // 4ch each  → 16 channel-slots
        static const int GT_TIER2_ZONES = 2;   // 8ch each  → 16 channel-slots
        static const int GT_TIER3_ZONES = 1;   // 16ch each → 16 channel-slots
        static const int GT_MAX_ZONES = 32;    // Array sizing
        // Per-category GT bucket pools. Index 0 unused, 1=LC, 2=BW.
        // LC pools get iso_level=1 (prio=2), BW pools get iso_level=0 (prio=0).
        int gt_bucket_logids[3][GT_TIER_COUNT][GT_MAX_ZONES];
        int gt_bucket_rr_ptr[3][GT_TIER_COUNT] = {{0,0,0,0}, {0,0,0,0}, {0,0,0,0}};
        int gt_bucket_zone_count[GT_TIER_COUNT] = {GT_TIER0_ZONES, GT_TIER1_ZONES, GT_TIER2_ZONES, GT_TIER3_ZONES};
        int gt_bucket_chl[GT_TIER_COUNT] = {2, 4, 8, 16};
        // Scale blocks inversely with channels so every tier has the same
        // total capacity (≈ 2ch × 68blk = 272 blocks).  Equal-capacity zones
        // make GC cost uniform regardless of zone width.
        int gt_bucket_blk[GT_TIER_COUNT] = {LARGE_ZONE_BLOCK, LARGE_ZONE_BLOCK/2, LARGE_ZONE_BLOCK/4, LARGE_ZONE_BLOCK/8};
        bool gt_bucket_initialized[3][GT_TIER_COUNT] = {{false,false,false,false}, {false,false,false,false}, {false,false,false,false}};
        std::mutex gt_bucket_init_lock;

        int gt_bucket_to_index(double bucket_val) {
            if (bucket_val >= 10) return 2;
            if (bucket_val >= 5) return 1;
            return 0;
        }

        // Bandwidth-driven routing. Thresholds (MB/s) chosen so that cold files
        // (background sync, log writers) → bucket 0, line-rate workloads
        // (transaction logs, large sequential write streams) → bucket 2.
        int gt_bucket_to_index_bw(double bw_mbs) {
            if (bw_mbs >= _config->gt_bw_thresh_3) return 3;  // 16ch — extreme bandwidth
            if (bw_mbs >= _config->gt_bw_thresh_2) return 2;  //  8ch — high bandwidth
            if (bw_mbs >= _config->gt_bw_thresh_1) return 1;  //  4ch — hot
            return 0;                       //  2ch — baseline (cold, medium, unpredicted)
        }

        // Compute the channel-id list for a given bucket+slot. Channels are
        // packed contiguously, modulo 16, so adjacent zones in the same bucket
        // share channels minimally and high-bw bucket zones (4 chl each, 8
        // zones, 32 slots > 16 chl) wrap exactly twice across the SSD.
        std::vector<int> gt_compute_channels(int bucket_idx, int slot_pos) {
            std::vector<int> channels;
            int width = gt_bucket_chl[bucket_idx];
            int num_channels = 16;

            int base = (slot_pos * width) % num_channels;
            for (int k = 0; k < width; k++) {
                channels.push_back((base + k) % num_channels);
            }
            return channels;
        }

        void initialize_gt_bucket(int bucket_idx, int inode_category) {
            double invalid_ratio_val = (bucket_idx >= 1) ? 5.0 : 0.0;
            int zones_for_bucket = gt_bucket_zone_count[bucket_idx];
            int chl_per_zone = gt_bucket_chl[bucket_idx];
            std::vector<Log*>* _logs = getLogs();
            int blk_per_zone = gt_bucket_blk[bucket_idx];
            for (int i = 0; i < zones_for_bucket; i++) {
                std::vector<int> dedicated_channels = gt_compute_channels(bucket_idx, i);
                int logid = allocate_zone_with_channels(inode_category, dedicated_channels,
                                                        LARGE_ZONE_DIE, LARGE_ZONE_PLANE, blk_per_zone);
                gt_bucket_logids[inode_category][bucket_idx][i] = logid;
                (*_logs)[logid]->set_expected_invalid_ratio(invalid_ratio_val);
                (*_logs)[logid]->set_expected_bandwidth(100000);
                (*_logs)[logid]->set_expected_capacity(4 * chl_per_zone * LARGE_ZONE_PLANE * blk_per_zone * 4);
            }
            gt_bucket_initialized[inode_category][bucket_idx] = true;
            printf("Initialized bucket cat=%d tier=%d (invalid_ratio=%.0f, chl/zone=%d) with %d zones\n",
                   inode_category, bucket_idx, invalid_ratio_val, chl_per_zone, zones_for_bucket);
        }



        int allocate_for_biza(int _inodeid, int biza_cnt = 0) {
            int inodeid = _inodeid;
            // // printf("allocate for biza %d\n", biza_cnt);
            // if (biza_cnt < 2) {
            //     inodeid = 0;
            // } else {
            //     inodeid = 1;
            // }
            inode2logid_lock.lock_shared();
            if (inode2logid.find(inodeid) != inode2logid.end()) {
                int cached_logid = inode2logid[inodeid];
                inode2logid_lock.unlock_shared();
                if (NexFS::allocateFromLog(cached_logid, ZONE_PAGE_SIZE)) {
                    // printf("BIZA inode %d allocate from assigned log %d\n", inodeid, cached_logid);
                    auto end = std::chrono::high_resolution_clock::now();
                    return cached_logid;
                }
                // printf("inode %d allocate from assigned log failed %d\n", inodeid, cached_logid);
            } else {
                // printf("inode %d not found\n", inodeid);
                inode2logid_lock.unlock_shared();
            }
            int allocated = allocate_biza(inodeid, biza_cnt);
            assert(allocated != -1);
            return allocated;
        };

        // add a lock for allocation
        int allocate_for_file2logid(int inodeid, int biza_cnt = 0) {
            // first, check whether the log is already assigned
            // lock the allocation

            // add time measurement in microsecond
            auto start = std::chrono::high_resolution_clock::now();

            // PERFECT_PREDICTION: Route to dedicated allocation method
            if (type == PERFECT_PREDICTION) {
                int inode_category = getInodeCategory(inodeid);
                return allocate_perfect_prediction(inodeid, inode_category);
            }

            if (type == BIZA || type == BIZA_eZNS) {
                // *** DEBUGGING ***
                // printf("ALLOC: allocate for biza %d\n", biza_cnt);
                return allocate_for_biza(inodeid, biza_cnt);
            } else {
                // printf("ALLOC: allocate Nonebiza for file %d\n", inodeid);
            }
            inode2logid_lock.lock_shared();
            if (inode2logid.find(inodeid) != inode2logid.end()) {
                int old_logid = inode2logid[inodeid];
                inode2logid_lock.unlock_shared();
                if (NexFS::allocateFromLog(old_logid, ZONE_PAGE_SIZE)) {
                    // printf("ALLOC: inode %d allocate from assigned log %d\n", inodeid, old_logid);
                    auto end = std::chrono::high_resolution_clock::now();
                    return old_logid;
                }
                // printf("REASSIGN: inode %d previous log %d is FULL, reallocating to new log\n", inodeid, old_logid);
            } else {
                // printf("ALLOC: inode %d first allocation (not in cache)\n", inodeid);
                inode2logid_lock.unlock_shared();
            }
            int inode_category = getInodeCategory(inodeid);

            // PRED_NO_BW is NOT handled here: it must reach allocate_ground_truth()
            // below, which routes it by the predicted overwrite-ratio range (the
            // "w/o BW" ablation). Previously it was caught here and became plain
            // static round-robin, so the overwrite range match was dead code.
            if (type == ROUND_ROBIN_SMALL_ZONE || type == ROUND_ROBIN_LARGE_ZONE || type == eZNS
                || type == PRED_NO_SZ) {
                if (round_robin_ptr[inode_category] == -1) {
                    initialize_allocation_for_category(inode_category);
                }
                assert(round_robin_ptr[inode_category] != -1);

                // Canonical eZNS harvest trigger (Model C — aux-zone promotion):
                // peek at the round-robin-selected baseline zone's write queue depth.
                // If it is above the high watermark, divert this inode to a freshly
                // created fat aux zone (harvested extra channels). The aux zone is a
                // standalone Log in the pool; it drains naturally via GC when full.
                if (type == eZNS) {
                    current_openlog_lock.lock_shared();
                    int rr_logid = current_open_logid[inode_category][round_robin_ptr[inode_category]];
                    current_openlog_lock.unlock_shared();
                    if (rr_logid >= 0) {
                        std::vector<Log*>* _logs = getLogs();
                        if ((unsigned int)rr_logid < _logs->size() && (*_logs)[rr_logid] != nullptr
                            && (*_logs)[rr_logid]->get_write_on_the_fly() > EZNS_WRITE_QD_HIGH_WATERM) {
                            int aux_logid = allocate_harvest_aux_zone(inode_category);
                            if (aux_logid >= 0 && NexFS::allocateFromLog(aux_logid, ZONE_PAGE_SIZE)) {
                                inode2logid_lock.lock();
                                inode2logid[inodeid] = aux_logid;
                                inode2logid_lock.unlock();
                                return aux_logid;
                            }
                            // Fall through to normal round-robin allocation if aux
                            // creation failed (pool exhausted) or allocateFromLog
                            // on the aux zone failed immediately.
                        }
                    }
                }

                if (round_robin_ptr[inode_category] != -1) {
                    current_openlog_lock.lock_shared();
                    if (NexFS::allocateFromLog(current_open_logid[inode_category][round_robin_ptr[inode_category]], ZONE_PAGE_SIZE)) {
                        inode2logid_lock.lock();
                        inode2logid[inodeid] = current_open_logid[inode_category][round_robin_ptr[inode_category]];
                        inode2logid_lock.unlock();
                        int ret = current_open_logid[inode_category][round_robin_ptr[inode_category]];
                        // All round-robin schemes (including canonical eZNS) share 32 baseline zones.
                        int mod = 32;
                        round_robin_ptr[inode_category] = (round_robin_ptr[inode_category] + 1) % mod;
                        current_openlog_lock.unlock_shared();
                        return ret;
                    } else {
                        current_openlog_lock.unlock_shared();
                        current_openlog_lock.lock();
                        if (NexFS::allocateFromLog(current_open_logid[inode_category][round_robin_ptr[inode_category]], ZONE_PAGE_SIZE)) {
                            inode2logid_lock.lock();
                            inode2logid[inodeid] = current_open_logid[inode_category][round_robin_ptr[inode_category]];
                            inode2logid_lock.unlock();
                            int ret = current_open_logid[inode_category][round_robin_ptr[inode_category]];
                            // All round-robin schemes (including canonical eZNS) share 32 baseline zones.
                            int mod = 32;
                            round_robin_ptr[inode_category] = (round_robin_ptr[inode_category] + 1) % mod;
                            current_openlog_lock.unlock();
                            return ret;
                        } else {
                            // allocate a new zone
                            if (type == ROUND_ROBIN_SMALL_ZONE || type == ROUND_ROBIN_LARGE_ZONE
                                || type == PRED_NO_BW || type == PRED_NO_SZ) {
                                // Allocate to specific channel based on round_robin_ptr
                                // 32 zones total (2 layers of 16), 1 channel each
                                int thislogid = allocate_round_robin_large_zone(inode_category);
                                current_open_logid[inode_category][round_robin_ptr[inode_category]] = thislogid;
                                assert(NexFS::allocateFromLog(thislogid, ZONE_PAGE_SIZE));
                            } else if (type == eZNS) {
                                // Canonical eZNS baseline replacement zones share large_zone
                                // geometry; harvest is orthogonal and only creates fat aux zones.
                                int thislogid = allocate_round_robin_large_eZNS_zone(inode_category);
                                current_open_logid[inode_category][round_robin_ptr[inode_category]] = thislogid;
                                assert(NexFS::allocateFromLog(thislogid, ZONE_PAGE_SIZE));
                            }
                            int ret = current_open_logid[inode_category][round_robin_ptr[inode_category]];
                            // All round-robin schemes (including canonical eZNS) share 32 baseline zones.
                            int mod = 32;
                            round_robin_ptr[inode_category] = (round_robin_ptr[inode_category] + 1) % mod;
                            current_openlog_lock.unlock();
                            return ret;
                        }
                    }
                    // printf("REASSIGN: current_open_log %d is also FULL for category %d\n", current_open_logid[inode_category], inode_category);
                } 
                // printf("ALLOC: check partial full blocks, %d available\n", (int)partial_full_blocks.size());
                {
                    std::lock_guard<std::mutex> pfb_lock(partial_full_blocks_lock);
                    if (partial_full_blocks.size() > 0) {
                        std::vector<int> erase_list;
                        int selected = -1;
                        for (int i = 0; i < partial_full_blocks.size(); i++) {
                            if (NexFS::allocateFromLog(partial_full_blocks[i], ZONE_PAGE_SIZE)) {
                                // printf("REASSIGN: inode %d reassigned to partial_full_block log %d\n", inodeid, partial_full_blocks[i]);
                                inode2logid_lock.lock();
                                inode2logid[inodeid] = partial_full_blocks[i];
                                inode2logid_lock.unlock();
                                selected = partial_full_blocks[i];
                                break;
                            } else {
                                erase_list.push_back(i);
                            }
                        }
                        for (int i = erase_list.size() - 1; i >= 0; i--) {
                            partial_full_blocks.erase(partial_full_blocks.begin() + erase_list[i]);
                        }
                        if (selected != -1) {
                            return selected;
                        }
                    }
                }
            }

            // // if not yet assigned or previous one is full, try to allocate a new log
            // if (type == ROUND_ROBIN_SMALL_ZONE) {
            //     // printf("ALLOC: allocate small zone for cate %d\n", inode_category);
            //     allocate_round_robin_small_zone(inodeid, inode_category);
            //     assert(NexFS::allocateFromLog(current_open_logid[inode_category], ZONE_PAGE_SIZE));
            // } else if (type == ROUND_ROBIN_LARGE_ZONE) {
            //     // printf("ALLOC: allocate large zone for cate %d\n", inode_category);
            //     allocate_round_robin_large_zone(inodeid, inode_category);
            //     assert(NexFS::allocateFromLog(current_open_logid[inode_category], ZONE_PAGE_SIZE));
            //     // printf("ALLOC: current open log %d\n", current_open_logid[inode_category]);
            // } else if (type == eZNS) {
            //     // printf("ALLOC: allocate eZNS large Zone for cate %d\n", inode_category);
            //     allocate_round_robin_large_eZNS_zone(inodeid, inode_category);
            //     assert(NexFS::allocateFromLog(current_open_logid[inode_category], ZONE_PAGE_SIZE));
            // } else 
            if (type == GROUND_TRUTH || type == PRED_NO_OW || type == PRED_NO_ISO || type == PRED_NO_BW) {
                // PRED_NO_ISO: same bandwidth-based tier routing as GROUND_TRUTH,
                // but without priority differentiation — all zones get uniform
                // priority 1 instead of latency=2 / bandwidth=1.
                // printf("ALLOC: allocate ground truth for inode %d\n", inodeid);
                int allocated = allocate_ground_truth(inodeid, inode_category, type);
                // int allocated = -1;
                if (allocated == -1) {
                    // printf("GT_FALLBACK: No prediction for inode %d, using fallback allocation\n", inodeid);
                    current_openlog_lock.lock_shared();
                    if (current_open_logid[inode_category][0] != -1) {
                        if (NexFS::allocateFromLog(current_open_logid[inode_category][0],      ZONE_PAGE_SIZE)) {
                            // printf("REASSIGN: inode %d FALLBACK to current_open_log %d (no prediction)\n", inodeid, current_open_logid[inode_category]);
                            inode2logid_lock.lock();
                            inode2logid[inodeid] = current_open_logid[inode_category][0];
                            inode2logid_lock.unlock();
                            int ret = current_open_logid[inode_category][0];
                            current_openlog_lock.unlock_shared();
                            return ret;
                        }
                    }
                    // printf("GT_FALLBACK: Creating default learning zone for inode %d category %d\n", inodeid, inode_category);
                    current_openlog_lock.unlock_shared();
                    current_openlog_lock.lock();
                    if (current_open_logid[inode_category][0] != -1) {
                        if (NexFS::allocateFromLog(current_open_logid[inode_category][0],      ZONE_PAGE_SIZE)) {
                            // printf("REASSIGN: inode %d FALLBACK to current_open_log %d (no prediction)\n", inodeid, current_open_logid[inode_category]);
                            inode2logid_lock.lock();
                            inode2logid[inodeid] = current_open_logid[inode_category][0];
                            inode2logid_lock.unlock();
                            int ret = current_open_logid[inode_category][0];
                            current_openlog_lock.unlock();
                            return ret;
                        }
                    }
                    current_open_logid[inode_category][0] = allocate_round_robin_large_learning_zone(inodeid, inode_category);
                    int ret = current_open_logid[inode_category][0];
                    assert(NexFS::allocateFromLog(current_open_logid[inode_category][0],  ZONE_PAGE_SIZE));
                    current_openlog_lock.unlock();
                    return ret;
                } else {
                    // inode2logid_lock.lock();
                    // inode2logid[inodeid] = allocated;
                    // inode2logid_lock.unlock();
                    // printf("allocated:%d\n", allocated);
                    return allocated;
                }
            }
            assert(current_open_logid[inode_category][0] != -1);
            auto end = std::chrono::high_resolution_clock::now();
            std::chrono::duration<double> elapsed = end - start;
            current_openlog_lock.lock();
            int ret = current_open_logid[inode_category][0];
            current_openlog_lock.unlock();
            // printf("allocate log %d, time taken in microsecond %f\n", current_open_logid[1], elapsed.count());
            return ret;
        };

        int allocate_round_robin_small_zone(int inodeid, int inode_category) {
            // Allocate the log from the zone pool
            // Zone* meta_zone = new Zone(0, 4, 4, 1, 400, 0);
            // Zone* data_zone0 = new Zone(1, 12, 4, 1, 400, 0);
            int log_id = NexFS::createLog(_ssd, SMALL_ZONE_CHL, SMALL_ZONE_DIE, SMALL_ZONE_PLANE, SMALL_ZONE_BLOCK, inode_category);
            current_open_logid[inode_category][0] = log_id;
            // int data_log_id0 = NexFS::createLog(_ssd, data_zone0);
            return log_id;
        };

        int static_rr_large_zone = 0;
        int static_rr_large_zone_reverse = 0;
        int static_rr_gt_coll = 0;
        int static_rr_gt_coll_reverse = 0;

        int allocate_round_robin_large_zone(int inode_category) {
            // large_zone/znsplus/biza: no priority isolation — all zones get iso_level=0
            int log_id = -1;
            if(_config->exec_type == 0) {
                // Zone channel width = static_zone_chl (default 2 = large_zone).
                // Wider zones stripe a file across more channels: higher BW but
                // more cross-file channel contention (worse tail isolation).
                int zw = _config->static_zone_chl > 0 ? _config->static_zone_chl : LARGE_ZONE_CHL;
                log_id = NexFS::createLog(_ssd, zw, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK, 0);
            } else {
                // Collocation replacement zone: confine to this category's channel
                // range (partition mode) or round-robin across all 16 (shared mode).
                int zw = _config->static_zone_chl > 0 ? _config->static_zone_chl : LARGE_ZONE_CHL;
                int lo, width; colloc_chl_range(inode_category, lo, width);
                int& rr = (inode_category == 1) ? static_rr_large_zone : static_rr_large_zone_reverse;
                std::vector<int> ch;
                for (int c = 0; c < zw; c++) ch.push_back(lo + (rr + c) % width);
                log_id = allocate_zone_with_channels(inode_category, ch,
                                                     LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK);
                rr = (rr + zw) % width;
            }
            
            // current_open_logid[inode_category] = log_id;
            // int data_log_id0 = NexFS::createLog(_ssd, data_zone0);
            return log_id;
        };

        int allocate_round_robin_large_eZNS_zone(int inode_category) {
            // Canonical eZNS baseline replacement: identical to large_zone geometry.
            // Elastic harvest is handled separately via allocate_harvest_aux_zone().
            auto start = std::chrono::high_resolution_clock::now();
            int log_id = -1;
            if(_config->exec_type == 0) {
                log_id = NexFS::createLog(_ssd, LARGE_ZONE_CHL, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK, 0);
            } else {
                // eZNS: no priority isolation — all zones get iso_level=0.
                // Round-robin across all 16 channels for both categories.
                if (inode_category == 1) {
                    log_id = NexFS::createLog(_ssd, LARGE_ZONE_CHL, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK, 0, false, static_rr_large_zone);
                    static_rr_large_zone = (static_rr_large_zone + LARGE_ZONE_CHL) % 16;
                } else {
                    log_id = NexFS::createLog(_ssd, LARGE_ZONE_CHL, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK, 0, true, 16 - static_rr_large_zone_reverse);
                    static_rr_large_zone_reverse = (static_rr_large_zone_reverse + LARGE_ZONE_CHL) % 16;
                }
            }
            auto end = std::chrono::high_resolution_clock::now();
                std::chrono::duration<double> elapsed = end - start;
            printf("create log %d, time taken in microsecond %f\n", log_id, elapsed.count());
            // current_open_logid[inode_category] = log_id;
            return log_id;
        };

        // Canonical eZNS (Model C — aux-zone promotion): create a "fat" auxiliary zone
        // whose channel width is LARGE_ZONE_CHL * EZNS_HARVEST_MULTIPLIER. Used when a
        // baseline zone's write queue depth indicates write-burst contention. The aux
        // zone is a standalone Log in the shared pool; it drains naturally via GC when
        // full, returning its channels to the SSD pool. No explicit release.
        int allocate_harvest_aux_zone(int inode_category) {
            if (inode_category < 0 || inode_category >= 3) inode_category = 1;
            int slot = ezns_aux_rr[inode_category];
            ezns_aux_rr[inode_category] = (slot + 1) % EZNS_MAX_AUX;
            int existing = ezns_aux_pool[inode_category][slot];
            std::vector<Log*>* _logs = getLogs();
            // Reuse the live aux zone in this slot (bounded spare). If it is
            // full, the caller's allocateFromLog() falls through to the essential
            // round-robin zone — i.e. overdrive is simply unavailable until a
            // spare is reclaimed (GC'd), exactly as when spares are exhausted.
            if (existing >= 0 && (unsigned int)existing < _logs->size()
                && (*_logs)[existing] != nullptr && !(*_logs)[existing]->isGCed) {
                return existing;
            }
            // Slot empty or its aux zone was GC'd (reclaimed): refill it. At most
            // EZNS_MAX_AUX aux zones per category are ever live, so the device is
            // never flooded.
            int log_id = NexFS::createLog(_ssd,
                                          LARGE_ZONE_CHL * EZNS_HARVEST_MULTIPLIER,
                                          LARGE_ZONE_DIE,
                                          LARGE_ZONE_PLANE,
                                          LARGE_ZONE_BLOCK,
                                          0);  // eZNS: no priority isolation
            ezns_aux_pool[inode_category][slot] = log_id;
            printf("eZNS overdrive: aux log %d in slot %d (%d ch x %d die x %d blk)\n",
                   log_id, slot, LARGE_ZONE_CHL * EZNS_HARVEST_MULTIPLIER,
                   LARGE_ZONE_DIE, LARGE_ZONE_BLOCK);
            return log_id;
        };

        int allocate_round_robin_large_learning_zone(int inodeid, int inode_category) {
            // add time measurement in microsecond

            // printf("create log %d, time taken in microsecond %f\n", log_id, elapsed.count());
            // microsecond overhead for creating a log
            auto start = std::chrono::high_resolution_clock::now();
            int log_id = -1;
            if(_config->exec_type == 0) {
                log_id = NexFS::createLog(_ssd, LEARNING_LARGE_ZONE_CHL, LEARNING_LARGE_ZONE_DIE, LEARNING_LARGE_ZONE_PLANE, LEARNING_LARGE_ZONE_BLOCK, inode_category);
            } else {
                // Collocation: all baselines use all 16 channels (% 16).
                // Differentiation is via scheduler priority only:
                //   prediction: iso=1/2 → LC gets prio=2, BW gets prio=0
                //   noiso: iso=0 → all traffic gets prio=0
                bool has_iso = (_config->baseline_name == "prediction" || _config->baseline_name == "ground_truth");
                int chl_wrap = 16;
                if (inode_category == 1) {
                    int iso = has_iso ? 1 : 0;
                    log_id = NexFS::createLog(_ssd, LARGE_ZONE_CHL, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK, iso, false, static_rr_gt_coll);
                    static_rr_gt_coll = (static_rr_gt_coll + LARGE_ZONE_CHL) % chl_wrap;
                } else {
                    int iso = has_iso ? 2 : 0;
                    log_id = NexFS::createLog(_ssd, LARGE_ZONE_CHL, LARGE_ZONE_DIE, LARGE_ZONE_PLANE, LARGE_ZONE_BLOCK, iso, true, 16 - static_rr_gt_coll_reverse);
                    static_rr_gt_coll_reverse = (static_rr_gt_coll_reverse + LARGE_ZONE_CHL) % chl_wrap;
                }
            }
            auto end = std::chrono::high_resolution_clock::now();
                std::chrono::duration<double> elapsed = end - start;
            printf("create log %d, time taken in microsecond %f\n", log_id, elapsed.count());
            current_open_logid[inode_category][0] = log_id;
            return log_id;
        };

        /**
         * Allocate a zone with specific channel assignments
         * Similar to allocate_round_robin_large_zone and allocate_round_robin_large_eZNS_zone,
         * but allows precise control over which channels are used.
         *
         * @param inode_category - Category of the inode (0 or 1)
         * @param channel_ids - Vector of specific channel IDs to use for this zone
         * @param die - Number of dies per channel
         * @param plane - Number of planes
         * @param block - Number of blocks
         * @return log_id of the created zone, or -1 on failure
         */
        int allocate_zone_with_channels(int inode_category, const std::vector<int>& channel_ids,
                                       int die, int plane, int block) {
            if (channel_ids.empty()) {
                printf("ERROR: allocate_zone_with_channels called with empty channel list\n");
                return -1;
            }

            auto start = std::chrono::high_resolution_clock::now();
            int num_channels = channel_ids.size();

            // Create zone with specific priority
            Zone* zone;
            if (_config->baseline_name == "ground_truth" || _config->baseline_name == "pretrained" ||
                _config->baseline_name == "prediction" || _config->baseline_name == "prediction_nobw" ||
                _config->baseline_name == "prediction_noow" ||
                _config->baseline_name == "prediction_nosz" || _config->baseline_name == "drifted") {
                // ML-guided baselines with isolation: iso_level = inode_category
                // cat 1 → iso_level=1 → prio=2, cat 2 → iso_level=2 → prio=0
                zone = new Zone(NexFS::getLogs()->size(), num_channels, die, plane, block, inode_category);
            } else {
                // All other baselines (prediction_noiso, ezns, large_zone, znsplus, biza):
                // no priority — all zones get iso_level=0 → prio=0
                zone = new Zone(NexFS::getLogs()->size(), num_channels, die, plane, block, 0);
            }

            // Register zone to specific channels
            bool success = _ssd->register_zone_specific_channels(zone, channel_ids);

            if (!success) {
                printf("ERROR: Failed to register zone with specific channels\n");
                delete zone;
                return -1;
            }

            // Create log
            Log* log = new Log(_ssd, zone);
            std::vector<Log*>* logs = NexFS::getLogs();
            logs->push_back(log);
            int log_id = logs->size() - 1;

            auto end = std::chrono::high_resolution_clock::now();
            std::chrono::duration<double> elapsed = end - start;

            printf("CHANNEL-SPECIFIC: Created log %d with %lu channels [", log_id, channel_ids.size());
            for (size_t i = 0; i < channel_ids.size(); i++) {
                printf("%d", channel_ids[i]);
                if (i < channel_ids.size() - 1) printf(", ");
            }
            printf("], time: %f us\n", elapsed.count() * 1000000);

            return log_id;
        };

        /**
         * Allocate for perfect_prediction baseline.
         * All files go to a single zone with 16 channels and 4 dies.
         * No GC is triggered (handled by skipping GC thread in filesystem.hpp).
         */
        int allocate_perfect_prediction(int inodeid, int inode_category) {
            // Check if zone already created for this category
            current_openlog_lock.lock_shared();
            if (current_open_logid[inode_category][0] != -1) {
                int logid = current_open_logid[inode_category][0];
                current_openlog_lock.unlock_shared();

                // Try to allocate from existing zone
                if (NexFS::allocateFromLog(logid, ZONE_PAGE_SIZE)) {
                    inode2logid_lock.lock();
                    inode2logid[inodeid] = logid;
                    inode2logid_lock.unlock();
                    return logid;
                }

                // Zone is full - create a new one
                current_openlog_lock.lock();
                // Double-check after acquiring write lock
                if (current_open_logid[inode_category][0] != -1 &&
                    NexFS::allocateFromLog(current_open_logid[inode_category][0], ZONE_PAGE_SIZE)) {
                    int ret = current_open_logid[inode_category][0];
                    inode2logid_lock.lock();
                    inode2logid[inodeid] = ret;
                    inode2logid_lock.unlock();
                    current_openlog_lock.unlock();
                    return ret;
                }
            } else {
                current_openlog_lock.unlock_shared();
                current_openlog_lock.lock();
            }

            // Create zone with all 16 channels and 4 dies
            std::vector<int> all_channels;
            for (int i = 0; i < 16; i++) {
                all_channels.push_back(i);
            }

            // Create zone: 16 channels, 4 dies, 1 plane, LEARNING_LARGE_ZONE_BLOCK blocks
            int new_logid = allocate_zone_with_channels(inode_category, all_channels,
                                                        4, 1, LEARNING_LARGE_ZONE_BLOCK);

            if (new_logid == -1) {
                printf("PERFECT_PREDICTION ERROR: Failed to create zone\n");
                current_openlog_lock.unlock();
                return -1;
            }

            current_open_logid[inode_category][0] = new_logid;
            printf("PERFECT_PREDICTION: Created zone %d with 16 channels, 4 dies for category %d\n",
                   new_logid, inode_category);

            // Allocate from the new zone
            if (!NexFS::allocateFromLog(new_logid, ZONE_PAGE_SIZE)) {
                printf("PERFECT_PREDICTION ERROR: Failed to allocate from newly created zone %d\n", new_logid);
                current_openlog_lock.unlock();
                return -1;
            }

            inode2logid_lock.lock();
            inode2logid[inodeid] = new_logid;
            inode2logid_lock.unlock();

            current_openlog_lock.unlock();
            return new_logid;
        };

        int allocate_nexzone(int inodeid, int inode_category) {
            // // if not, try to assign an new log with the log pool
            // // first get the prediction results from the IOMonitor
            // IOPrediction prediction = NexFS::_iomonitor.getPrediction(inodeid);
            // // find the best match log
            // int logid = NexFS::_zone_pool.findMatchLog(prediction.bandwidth, prediction.priority, prediction.size, prediction.invalid_ratio);
            // // if match, assign the log
            // if (logid != -1) {
            //     inode2logid_lock.lock();
            //     inode2logid[inodeid] = logid;
            //     inode2logid_lock.unlock();
            //     return logid;
            // }
            return -1;
        };

        int allocate_ground_truth(int inodeid, int inode_category, NexFS::AllocationScheme::AllocationSchemeType type) {
            int bucket_idx;

            // Collocation mode (exec_type == 1): BW files (cat=2) have no ML
            // predictions.  Route them to their own per-category bucket-0 pool
            // (2ch zones, iso_level=0 → prio=0).  LC files (cat=1) still use
            // ML-predicted bandwidth routing below.
            if (_config->exec_type == 1 && inode_category == 2) {
                bucket_idx = 0;  // default tier for unpredicted BW traffic
                goto bucket_alloc;
            }

            {
            // exec_type == 0: Single workload mode - per-bucket round-robin allocation
            // NexZNS groups files by predicted invalid ratio into 3 buckets (0, 5, 10)
            // Each bucket has a pool of open zones with round-robin allocation
            // Zone parameters match Static baseline (2ch × 2die × 68blocks = 272 blocks)
            std::vector<double> prediction;
            NexFS::_iomonitor->get_prediction(inodeid, prediction);
            if (prediction.size() == 0) {
                return -1;
            }

            double original_invalid = (prediction)[0] * 10;
            double invalid_ratio = (prediction)[0] * 10;
            if (invalid_ratio > 7) {
                invalid_ratio = 10;
            } else if (invalid_ratio > 3) {
                invalid_ratio = 5;
            } else {
                invalid_ratio = 0;
            }
            double file_bandwidth = (prediction)[1] / 1024.0 / 1024.0;
            if (_config->bw_thread_scale > 1)
                file_bandwidth *= _config->bw_thread_scale;
            double file_size = (prediction)[2] / 1024.0 / 1024.0;

            inode2metrics_lock.lock();
            inode2bandwidth[inodeid] = file_bandwidth;
            inode2bwallocated[inodeid] = true;
            inode2metrics_lock.unlock();

            // Bucket routing:
            //   default GROUND_TRUTH path → route by predicted bandwidth so the
            //     bandwidth signal in the .npy actually changes placement.
            //   PRED_NO_BW (bandwidth ablation) → fall back to legacy
            //     overwrite-ratio routing.
            //   PRED_NO_OW (overwrite ablation) → put everything in bucket 0.
            if (type == PRED_NO_OW) {
                bucket_idx = 0;
            } else if (type == PRED_NO_BW) {
                bucket_idx = gt_bucket_to_index(invalid_ratio);
            } else if (type == PRED_NO_ISO) {
                // No isolation: same BW-driven tier routing as prediction.
                // Zones get identical channel widths (up to 8ch); the only
                // difference is scheduling priority (all prio=0, no LC fast-path).
                bucket_idx = gt_bucket_to_index_bw(file_bandwidth);
                if (bucket_idx > 2) bucket_idx = 2;  // cap at 8ch (bucket 2)
            } else {
                bucket_idx = gt_bucket_to_index_bw(file_bandwidth);
            }
            }

        bucket_alloc:
            // Lazily initialize this category's bucket pool
            if (!gt_bucket_initialized[inode_category][bucket_idx]) {
                gt_bucket_init_lock.lock();
                if (!gt_bucket_initialized[inode_category][bucket_idx]) {
                    initialize_gt_bucket(bucket_idx, inode_category);
                }
                gt_bucket_init_lock.unlock();
            }

            // Reuse GC destination zones from partial_full_blocks FIRST.
            // GC destination zones hold valid data from reclaimed zones. Without reuse,
            // they become orphaned, wasting SSD capacity and triggering cascading GC.
            // Also proactively replace any GC'd bucket slots with reusable zones.
            int zones_for_bucket = gt_bucket_zone_count[bucket_idx];
            std::vector<Log*>* _logs = getLogs();
            double invalid_ratio_val = (bucket_idx >= 1) ? 5.0 : 0.0;

            // GT harvest: for bucket-0 (2ch) zones, apply the same QD-based
            // promotion as eZNS — when the round-robin zone's write queue depth
            // exceeds the threshold, divert to a 4ch aux zone.  This gives cold
            // files adaptive burst capacity without changing tiering logic.
            if (bucket_idx == 0) {
                int rr_pos = gt_bucket_rr_ptr[inode_category][0];
                int rr_logid = gt_bucket_logids[inode_category][0][rr_pos];
                if (rr_logid >= 0) {
                    std::vector<Log*>* _hlogs = getLogs();
                    if ((unsigned int)rr_logid < _hlogs->size() && (*_hlogs)[rr_logid] != nullptr
                        && (*_hlogs)[rr_logid]->get_write_on_the_fly() > EZNS_WRITE_QD_HIGH_WATERM) {
                        int aux_logid = allocate_harvest_aux_zone(inode_category);
                        if (aux_logid >= 0 && NexFS::allocateFromLog(aux_logid, ZONE_PAGE_SIZE)) {
                            inode2logid_lock.lock();
                            inode2logid[inodeid] = aux_logid;
                            inode2logid_lock.unlock();
                            return aux_logid;
                        }
                    }
                }
            }

            // Proactively replace GC'd slots with partial_full_blocks (tier 0 only)
            // Tiers 1-3 (4ch/8ch/16ch) skip reuse: GC zones are 2ch wide, not a match
            if (bucket_idx == 0) {
                std::lock_guard<std::mutex> pfb_lock(partial_full_blocks_lock);
                for (int s = 0; s < zones_for_bucket && !partial_full_blocks.empty(); s++) {
                    int slot_logid = gt_bucket_logids[inode_category][bucket_idx][s];
                    if (slot_logid == -1 || (*_logs)[slot_logid] == nullptr ||
                        (*_logs)[slot_logid]->isGCed || (*_logs)[slot_logid]->isPageCopied) {
                        int reused = partial_full_blocks.back();
                        partial_full_blocks.pop_back();
                        gt_bucket_logids[inode_category][bucket_idx][s] = reused;
                        printf("GT_PROACTIVE_REUSE: cat=%d zone %d in bucket %d slot %d\n", inode_category, reused, bucket_idx, s);
                    }
                }
            }

            for (int attempt = 0; attempt < zones_for_bucket; attempt++) {
                int pos = gt_bucket_rr_ptr[inode_category][bucket_idx];
                int logid = gt_bucket_logids[inode_category][bucket_idx][pos];
                gt_bucket_rr_ptr[inode_category][bucket_idx] = (pos + 1) % zones_for_bucket;

                if (logid == -1 || (*_logs)[logid] == nullptr || (*_logs)[logid]->isGCed || (*_logs)[logid]->isPageCopied) {
                    // Slot is GC'd or invalid — try reusing a GC destination zone (tier 0 only)
                    if (bucket_idx == 0) {
                        std::lock_guard<std::mutex> pfb_lock(partial_full_blocks_lock);
                        for (auto it = partial_full_blocks.begin(); it != partial_full_blocks.end(); ++it) {
                            if (NexFS::allocateFromLog(*it, ZONE_PAGE_SIZE)) {
                                gt_bucket_logids[inode_category][bucket_idx][pos] = *it;
                                inode2logid_lock.lock();
                                inode2logid[inodeid] = *it;
                                inode2logid_lock.unlock();
                                int reused = *it;
                                partial_full_blocks.erase(it);
                                printf("GT_REUSE: cat=%d zone %d bucket %d slot %d\n", inode_category, reused, bucket_idx, pos);
                                return reused;
                            }
                        }
                    }
                    // Create a fresh zone for this slot using the bucket's
                    // per-zone channel width and equal-capacity block count.
                    std::vector<int> dedicated_channels = gt_compute_channels(bucket_idx, pos);
                    int chl_per_zone = gt_bucket_chl[bucket_idx];
                    int blk_per_zone = gt_bucket_blk[bucket_idx];
                    int new_logid = allocate_zone_with_channels(inode_category, dedicated_channels,
                                                                LARGE_ZONE_DIE, LARGE_ZONE_PLANE, blk_per_zone);
                    (*_logs)[new_logid]->set_expected_invalid_ratio(invalid_ratio_val);
                    (*_logs)[new_logid]->set_expected_bandwidth(100000);
                    (*_logs)[new_logid]->set_expected_capacity(4 * chl_per_zone * LARGE_ZONE_PLANE * blk_per_zone * 4);
                    gt_bucket_logids[inode_category][bucket_idx][pos] = new_logid;
                    if (NexFS::allocateFromLog(new_logid, ZONE_PAGE_SIZE)) {
                        inode2logid_lock.lock();
                        inode2logid[inodeid] = new_logid;
                        inode2logid_lock.unlock();
                        return new_logid;
                    }
                    continue;
                }
                if (NexFS::allocateFromLog(logid, ZONE_PAGE_SIZE)) {
                    inode2logid_lock.lock();
                    inode2logid[inodeid] = logid;
                    inode2logid_lock.unlock();
                    return logid;
                }
                // Zone is full — try reusing a GC destination zone (tier 0 only)
                if (bucket_idx == 0) {
                    std::lock_guard<std::mutex> pfb_lock(partial_full_blocks_lock);
                    for (auto it = partial_full_blocks.begin(); it != partial_full_blocks.end(); ++it) {
                        if (NexFS::allocateFromLog(*it, ZONE_PAGE_SIZE)) {
                            gt_bucket_logids[inode_category][bucket_idx][pos] = *it;
                            inode2logid_lock.lock();
                            inode2logid[inodeid] = *it;
                            inode2logid_lock.unlock();
                            int reused = *it;
                            partial_full_blocks.erase(it);
                            printf("GT_REUSE: cat=%d zone %d bucket %d slot %d (full)\n", inode_category, reused, bucket_idx, pos);
                            return reused;
                        }
                    }
                }
                // No reusable zone — create a fresh zone using this bucket's
                // per-zone channel width and equal-capacity block count.
                {
                    std::vector<int> dedicated_channels = gt_compute_channels(bucket_idx, pos);
                    int chl_per_zone = gt_bucket_chl[bucket_idx];
                    int blk_per_zone = gt_bucket_blk[bucket_idx];
                    int new_logid = allocate_zone_with_channels(inode_category, dedicated_channels,
                                                                LARGE_ZONE_DIE, LARGE_ZONE_PLANE, blk_per_zone);
                    (*_logs)[new_logid]->set_expected_invalid_ratio(invalid_ratio_val);
                    (*_logs)[new_logid]->set_expected_bandwidth(100000);
                    (*_logs)[new_logid]->set_expected_capacity(4 * chl_per_zone * LARGE_ZONE_PLANE * blk_per_zone * 4);
                    gt_bucket_logids[inode_category][bucket_idx][pos] = new_logid;
                    if (NexFS::allocateFromLog(new_logid, ZONE_PAGE_SIZE)) {
                        inode2logid_lock.lock();
                        inode2logid[inodeid] = new_logid;
                        inode2logid_lock.unlock();
                        return new_logid;
                    }
                }
            }
            // Should not reach here — every full/GC'd slot gets replaced inline
            printf("WARNING: allocate_ground_truth fallback cat=%d bucket=%d\n", inode_category, bucket_idx);
            return -1;
        };

        // ===== Misprediction handling (paper §3.3.1) =====

        // Recent bandwidth demand (MB/s) of a file since the previous scan,
        // normalized by the file's ACTIVE I/O time in the interval (not wall
        // clock). This matches how the prediction is defined (an active-time
        // average BW), so the signal is directly comparable and fluctuates
        // around the true mean instead of being biased low by idle periods.
        // Returns <0 when: the file has no stats, it is the first observation
        // (baseline only), or the file was idle / did too little I/O this
        // interval (no fresh demand signal — leave provisioning unchanged).
        double mp_recent_bandwidth_mbs(int inodeid, double /*interval_sec*/) {
            file_io_stats_lock.lock_shared();
            auto it = file_io_stats.find(inodeid);
            if (it == file_io_stats.end()) { file_io_stats_lock.unlock_shared(); return -1.0; }
            FileIOStatistics* s = it->second;
            file_io_stats_lock.unlock_shared();
            long long cur_bytes  = s->total_read_bytes.load() + s->total_write_bytes.load()
                                 + s->post_eviction_bytes.load();
            long long cur_active = s->total_active_time_us.load();
            long long last_bytes = 0, last_active = 0;
            bool had = false;
            {
                std::lock_guard<std::mutex> lk(mp_lock);
                auto bitr = mp_lastbytes.find(inodeid);
                had = (bitr != mp_lastbytes.end());
                if (had) {
                    last_bytes = bitr->second;
                    auto aitr = mp_lastactive.find(inodeid);
                    last_active = (aitr != mp_lastactive.end()) ? aitr->second : 0;
                }
                mp_lastbytes[inodeid] = cur_bytes;
                mp_lastactive[inodeid] = cur_active;
            }
            if (!had) return -1.0;  // first observation → baseline only
            long long dbytes  = cur_bytes  - last_bytes;  if (dbytes  < 0) dbytes  = 0;
            long long dactive = cur_active - last_active; if (dactive < 0) dactive = 0;
            // Need a minimum of real I/O activity this interval, else the file is
            // idle (no demand signal) or the sample is too small to trust.
            if (dactive < 1000 || dbytes <= 0) return -1.0;  // <1ms active this interval
            double bw = (dbytes / (1024.0 * 1024.0)) / (dactive / 1000000.0);
            if (_config->bw_thread_scale > 1) bw *= _config->bw_thread_scale;
            return bw;
        }

        // Redirect a file's FUTURE I/O into a specific channel-width tier's zone
        // pool. Best-effort with FINITE spares (paper §3.1.2): the handler only
        // REUSES the tier's fixed round-robin pool (lazily initialized once) and
        // returns -1 when every zone in it is full/GC'd — the caller records that
        // as a failed grow. It deliberately does NOT spawn unbounded new zones
        // (which would let a tight threshold flood the device, exactly the
        // runaway the bounded eZNS spare-pool also avoids). New zones are only
        // ever created by the normal write path.
        int mp_allocate_into_bucket(int inode_category, int bucket_idx) {
            if (!gt_bucket_initialized[inode_category][bucket_idx]) {
                gt_bucket_init_lock.lock();
                if (!gt_bucket_initialized[inode_category][bucket_idx])
                    initialize_gt_bucket(bucket_idx, inode_category);
                gt_bucket_init_lock.unlock();
            }
            int zones_for_bucket = gt_bucket_zone_count[bucket_idx];
            std::vector<Log*>* _logs = getLogs();
            for (int attempt = 0; attempt < zones_for_bucket; attempt++) {
                int pos = gt_bucket_rr_ptr[inode_category][bucket_idx];
                int logid = gt_bucket_logids[inode_category][bucket_idx][pos];
                gt_bucket_rr_ptr[inode_category][bucket_idx] = (pos + 1) % zones_for_bucket;
                if (logid >= 0 && (size_t)logid < _logs->size() && (*_logs)[logid] != nullptr
                    && !(*_logs)[logid]->isGCed && !(*_logs)[logid]->isPageCopied
                    && NexFS::allocateFromLog(logid, ZONE_PAGE_SIZE)) {
                    return logid;  // reuse an existing zone in this tier
                }
            }
            return -1;  // finite wider-tier capacity exhausted → best-effort grow denied
        }

        // One pass of misprediction detection + handling over all mapped files.
        // For each file: compare recent demand to the bandwidth its zone was
        // provisioned for; if it deviates by more than alpha AND now maps to a
        // different tier, redirect future I/O (grow/shrink, best-effort) and
        // re-center the provisioned baseline to the observed demand (hysteresis).
        // The current tier is derived from the provisioned bandwidth (not read
        // from the shared `logs` vector) so detection needs no global lock; only
        // the redirect/zone-creation runs under writeCallbackLock.
        void run_misprediction_scan() {
            if (NexFS::stop_flag) return;
            double alpha = _config->mispredict_threshold;
            double interval_sec = _config->mispredict_interval > 0 ? _config->mispredict_interval : 1.0;

            std::vector<int> inodes;
            inode2logid_lock.lock_shared();
            inodes.reserve(inode2logid.size());
            for (auto& kv : inode2logid) inodes.push_back(kv.first);
            inode2logid_lock.unlock_shared();

            for (int inodeid : inodes) {
                // Reference bandwidth = what the file is currently provisioned
                // for. Seeded from the predicted BW (inode2bandwidth) the first
                // time we see the file, then re-centered to observed demand on
                // each trigger. Current tier is tracked explicitly so a
                // best-effort grow that is denied doesn't corrupt tier tracking.
                inode2metrics_lock.lock_shared();
                auto bit = inode2bandwidth.find(inodeid);
                bool has_pred = (bit != inode2bandwidth.end());
                double pred_bw = has_pred ? bit->second : -1.0;
                inode2metrics_lock.unlock_shared();
                if (!has_pred || pred_bw <= 0) continue;  // e.g. unpredicted collocation BW files

                double recent_bw = mp_recent_bandwidth_mbs(inodeid, interval_sec);
                if (recent_bw < 0) continue;  // first observation / idle this interval

                double ref_bw;
                int cur_bucket;
                {
                    std::lock_guard<std::mutex> lk(mp_lock);
                    auto rit = mp_refbw.find(inodeid);
                    if (rit == mp_refbw.end()) {              // first handling of this file
                        ref_bw = pred_bw;
                        cur_bucket = gt_bucket_to_index_bw(pred_bw);
                        mp_refbw[inodeid] = ref_bw;
                        mp_curbucket[inodeid] = cur_bucket;
                    } else {
                        ref_bw = rit->second;
                        cur_bucket = mp_curbucket[inodeid];
                    }
                }

                double dev = std::fabs(recent_bw - ref_bw) / ref_bw;
                if (dev <= alpha) continue;   // within the band → hysteresis, ignore

                mp_detected.fetch_add(1);     // a misprediction is detected/triggered
                int target_bucket = gt_bucket_to_index_bw(recent_bw);

                if (target_bucket == cur_bucket) {
                    // Demand shifted but stays in the same channel-width tier: no
                    // redirect needed, just acknowledge (re-center) the new demand.
                    std::lock_guard<std::mutex> lk(mp_lock);
                    mp_refbw[inodeid] = recent_bw;
                    continue;
                }

                int inode_category = getInodeCategory(inodeid);
                int dir = (target_bucket > cur_bucket) ? +1 : -1;

                // Redirect under the global alloc lock so it never races the
                // write path on the shared `logs` vector.
                ::writeCallbackLock.lock();
                int new_logid = mp_allocate_into_bucket(inode_category, target_bucket);
                if (new_logid >= 0) {
                    inode2logid_lock.lock();
                    inode2logid[inodeid] = new_logid;  // redirect FUTURE I/O, no migration
                    inode2logid_lock.unlock();
                }
                ::writeCallbackLock.unlock();

                if (new_logid < 0) {
                    // Best-effort grow denied (finite wider-tier spares full).
                    if (dir > 0) mp_grow_failed.fetch_add(1);
                    std::lock_guard<std::mutex> lk(mp_lock);
                    mp_refbw[inodeid] = recent_bw;  // re-center; retry only on a new demand shift
                    continue;
                }

                if (dir > 0) mp_grow_count.fetch_add(1); else mp_shrink_count.fetch_add(1);
                {
                    std::lock_guard<std::mutex> lk(mp_lock);
                    mp_refbw[inodeid] = recent_bw;      // re-provision to actual (re-centers band)
                    mp_curbucket[inodeid] = target_bucket;
                    mp_adjusted.insert(inodeid);
                    auto lit = mp_lastdir.find(inodeid);
                    if (lit != mp_lastdir.end() && lit->second != dir) {
                        mp_oscillation_count.fetch_add(1);
                        mp_oscillated.insert(inodeid);
                    }
                    mp_lastdir[inodeid] = dir;
                }
            }
        }

        // End-of-run one-line summary; parsed by the threshold-sweep driver.
        // Called after stop_flag (replay threads finished), same as the other
        // end-of-run dumpers, so iterating the logs vector here is safe.
        void print_mispredict_summary() {
            std::vector<Log*>* _logs = getLogs();
            size_t total_zones = _logs ? _logs->size() : 0;
            // Fragmentation proxy: total provisioned channel-width summed over
            // live zones. For the same workload, more/wider zones = more
            // provisioning spread = more capacity/bandwidth fragmentation.
            long long sum_zone_channels = 0;
            if (_logs) {
                for (size_t i = 0; i < _logs->size(); i++) {
                    Log* lg = (*_logs)[i];
                    if (lg == nullptr || lg->isGCed) continue;
                    if (lg->getWrittenPages() <= 0) continue;  // never-used zone
                    sum_zone_channels += lg->get_zone()->get_num_channels();
                }
            }
            size_t adjusted, oscillated;
            {
                std::lock_guard<std::mutex> lk(mp_lock);
                adjusted = mp_adjusted.size();
                oscillated = mp_oscillated.size();
            }
            printf("MISPREDICT_RESULT_JSON: {\"threshold\": %.3f, \"interval_s\": %d, "
                   "\"detected\": %lld, \"grow\": %lld, \"shrink\": %lld, \"grow_failed\": %lld, "
                   "\"oscillation\": %lld, \"files_adjusted\": %zu, \"files_oscillated\": %zu, "
                   "\"total_zones\": %zu, \"sum_zone_channels\": %lld}\n",
                   _config->mispredict_threshold, _config->mispredict_interval,
                   mp_detected.load(), mp_grow_count.load(), mp_shrink_count.load(),
                   mp_grow_failed.load(), mp_oscillation_count.load(), adjusted, oscillated,
                   total_zones, sum_zone_channels);
            fflush(stdout);
        }

        bool add_file_bw(int inodeid) {
            int logid = -1;
            inode2logid_lock.lock_shared();
            if (inode2logid.find(inodeid) != inode2logid.end()) {
                logid = inode2logid[inodeid];
            }
            inode2logid_lock.unlock_shared();
            if (logid == -1) {
                return false;
            }
            inode2metrics_lock.lock_shared();
            double bw = -1.0;
            bool allocated = false;
            if ( inode2bandwidth.find(inodeid) != inode2bandwidth.end() ) {
                bw = inode2bandwidth[inodeid];
                allocated = inode2bwallocated[inodeid];
            }
            inode2metrics_lock.unlock_shared();
            if (bw < 0.0) {
                return false;
            } 
            if (allocated) {
                return false;
            }
            inode2metrics_lock.lock();
            inode2bwallocated[inodeid] = true;
            inode2metrics_lock.unlock();
            std::vector<Log*>* _logs = getLogs();
            (*_logs)[logid]->add_file_bw_to_zone(bw);
            return true;
        };

        bool rm_file_bw(int inodeid) {
            int logid = -1;
            inode2logid_lock.lock_shared();
            if (inode2logid.find(inodeid) != inode2logid.end()) {
                logid = inode2logid[inodeid];
            }
            inode2logid_lock.unlock_shared();
            if (logid == -1) {
                return false;
            }
            inode2metrics_lock.lock_shared();
            double bw = -1.0;
            bool allocated = true;
            if ( inode2bandwidth.find(inodeid) != inode2bandwidth.end() ) {
                bw = inode2bandwidth[inodeid];
                allocated = inode2bwallocated[inodeid];
            }
            inode2metrics_lock.unlock_shared();
            if (bw < 0.0) {
                return false;
            } 
            if (!allocated) {
                return false;
            }
            inode2metrics_lock.lock();
            inode2bwallocated[inodeid] = false;
            inode2metrics_lock.unlock();
            std::vector<Log*>* _logs = getLogs();
            (*_logs)[logid]->rm_file_bw_from_zone(bw);
            return true;
        };

        int allocate_biza(int inodeid, int biza_cnt) {
            // Initialize zones if not already done
            if (round_robin_ptr[1] == -1) {
                initialize_allocation_for_category(1);
            }

            double invalid_ratio = (biza_cnt >= 2) ? 5 : 0;

            // Determine zone range: 64 zones total (4 layers of 16), 2 layers per invalid ratio
            // cold (invalid_ratio=0) -> zones 0-31 (2 layers of 16)
            // hot (invalid_ratio=5) -> zones 32-63 (2 layers of 16)
            int zone_start = (invalid_ratio == 0) ? 0 : 32;

            // Random select within range (32 zones per category)
            int zone_idx = zone_start + (tl_rng() % 32);

            // Try allocate from existing zone
            current_openlog_lock.lock_shared();
            if (current_open_logid[1][zone_idx] != -1) {
                if (NexFS::allocateFromLog(current_open_logid[1][zone_idx], ZONE_PAGE_SIZE)) {
                    printf("Allocating BIZA file to zone %d\n", zone_idx);
                    inode2logid_lock.lock();
                    inode2logid[inodeid] = current_open_logid[1][zone_idx];
                    inode2logid_lock.unlock();
                    int ret = current_open_logid[1][zone_idx];
                    current_openlog_lock.unlock_shared();
                    return ret;
                }
            }
            current_openlog_lock.unlock_shared();

            // Zone full or not exist - create new one and replace
            current_openlog_lock.lock();
            // Double-check after acquiring exclusive lock
            if (current_open_logid[1][zone_idx] != -1) {
                if (NexFS::allocateFromLog(current_open_logid[1][zone_idx], ZONE_PAGE_SIZE)) {
                    printf("Allocating BIZA file to zone %d\n", zone_idx);
                    inode2logid_lock.lock();
                    inode2logid[inodeid] = current_open_logid[1][zone_idx];
                    inode2logid_lock.unlock();
                    int ret = current_open_logid[1][zone_idx];
                    current_openlog_lock.unlock();
                    return ret;
                }
            }

            // Allocate new zone
            int new_logid = allocate_round_robin_large_zone(1);

            // Set invalid ratio based on zone_idx layer to ensure consistency
            // Layers 1-2 (zones 0-31): cold, invalid_ratio = 0
            // Layers 3-4 (zones 32-63): hot, invalid_ratio = 5
            std::vector<Log*>* _logs = getLogs();
            double zone_invalid_ratio = (zone_idx < 32) ? 0 : 5;
            (*_logs)[new_logid]->set_expected_invalid_ratio(zone_invalid_ratio);
            current_open_logid[1][zone_idx] = new_logid;
            current_openlog_lock.unlock();
            printf("Allocating new BIZA log %d, replacing %d\n", new_logid, zone_idx);

            assert(NexFS::allocateFromLog(new_logid, ZONE_PAGE_SIZE));
            inode2logid_lock.lock();
            inode2logid[inodeid] = new_logid;
            inode2logid_lock.unlock();

            return new_logid;
        };
    };
}
#endif