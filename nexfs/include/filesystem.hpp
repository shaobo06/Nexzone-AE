#ifndef FILESYS_H
#define FILESYS_H

#include <include/experiment_config.hpp>
// the command line tty to display on the screen
// #define OUTPUT_CMD_TTY "/dev/pts/29"

// size of each data block
#define FS_BLOCK_SIZE 16384
// max number of data blocks for each file
#define MAX_BLOCKS 127
// max number of extents for each file
#define MAX_EXTENT 127
#define US_PER_SEC 1000000

#include <include/pagecache.hpp>
#include <include/dentry.hpp>
#include <include/inode.hpp>
#include <include/pagecache.hpp>
#include <include/inode.hpp>
#include <include/log.hpp>
#include <include/iomonitor.hpp>
#include <include/zonepool.hpp>
// #include <include/utils.hpp>

#include <atomic>
#include <shared_mutex>
#include <mutex>
#include <vector>
#include <queue>
#include <unordered_map>
#include <string>
#include <thread>



namespace NexFS {
    /**  File System Data Structures **/
    void persistInode(INode* inode, unsigned int logid);
    void fsinit(ExperimentConfig* config);
    // void bio_replay_init(ExperimentConfig* config);
    int open(const char* path, int flags);
    int close();
    int read(int fd, char* buffer, int size, int offset, int ccoalescing, int category);
    int write(int fd, char* buffer, int size, int offset, int category);
    int read_bio(int fd, char* buffer, int size, int offset, int ccoalescing, int category);
    int write_bio(int fd, char* buffer, int size, int offset, int category);
    bool remove_file_bw(int fd);
    bool add_file_bw(int fd);

    
    void unlink(int fd);
    // int fsync();
    void sync();
    void drop_page_cache();
    // this need to be thread safe
    void updateMapping(VirtAddress va, PhyAddress lba);
    // this is for getting the baseline name
    std::string getBaselineName();
    void readahead(int fd, int count, int offset);
    void fadvise64(int fd, off_t offset, off_t len, int advice);
    off_t getCacheUsed();
    double getCacheHitRatio();
    std::vector<int> get_clean_dirty_pages();
    
    std::vector<int> all_inodes;
    std::vector<std::string> all_filenames;
    std::shared_timed_mutex inode_map_lock;


    void record_inode_file_mapping(int inodeid, std::string filename) {
        inode_map_lock.lock();
        all_inodes.push_back(inodeid);
        // printf("filename: %s\n", filename.c_str());
        all_filenames.push_back(filename);
        inode_map_lock.unlock();
    }

    void dump_inode_mappings_to_file(std::string filename);

    // void dump_all_requests();
    void dump_all_requests_to_file(std::string filename);
    void dump_gcreq_and_backgroundreq_to_file(std::string filename_gcreq, std::string filename_bgreq);
    void dump_gc_times_to_file(std::string filename);
    void dump_all_gc_requests_to_file(std::string filename);
    void dump_gc_writepage_metadata_to_file(std::string filename);
    void dump_gc_log_info_to_file(std::string filename);

    void setInodeCategory(int inodeid, int category);
    int getInodeCategory(int inodeid);
}


std::vector<IORequest*> all_completed_requests;


#define FIRST_RUN
// #define ON_DISK
#define USE_NEXZONE

#define META_LOG_ID 0
#define DATA_LOG_ID 1

#ifdef USE_NEXZONE

// for Regular Workload
#define NUM_CHANNELS 16
#define NUM_DIES_PER_CHL 4
#define NUM_PLANES_PER_DIE 1
#define NUM_BLOCKS_PER_PLANE 512
// for GC

#define MAX_ZONES 16

#endif

#define FS_ERROR_MSG "FS Error: "
#define FS_PRINT_ERROR(msg) std::cerr << FS_ERROR_MSG << msg << std::endl;


std::vector<std::thread> bg_io_threads;
std::thread periodic_sync_thread;
std::thread display_thread;
std::thread update_thread;


void NexFS::dump_gcreq_and_backgroundreq_to_file(std::string filename_gcreq, std::string filename_bgreq) {
    printf("Dumping GC and Background Requests to file\n");
    FILE* fd = fopen(filename_bgreq.c_str(), "w");
    cq_lock.lock();
    printf("Dumping %d background requests\n", background_requests.size());
    for (auto req : background_requests) {
        // print req type, batch size, each piece of lateny, time_issued_posix, time_completed_posix
        fprintf(fd, "%d %d %d %ld %ld %ld %ld %ld %ld %ld %d %d %d %u %d %d %d %d %d %d %u %d\n",
                    req->rw,
                    req->batch_page_size,
                    req->coalescing,
                    req->time_issued_cache - req->time_issued_posix,
                    req->time_issued_io - req->time_issued_cache,
                    req->time_issued_ssd - req->time_issued_io,
                    req->time_completed_io - req->time_issued_ssd,
                    req->time_completed_posix - req->time_completed_io,
                    req->time_issued_posix,
                    req->time_completed_posix,
                    req->category,
                    req->regenerated,
                    req->logid,
                    req->va.inode,
                    req->posix_queue_size,
                    req->io_queue_size,
                    req->is_gc_write,   // Column 17: is_gc_write flag
                    req->chl_id,        // Column 18: channel ID (-1 if cache hit)
                    req->chip_id,       // Column 19: die/chip ID (-1 if cache hit)
                    req->was_throttled, // Column 20: was_throttled flag (eZNS congestion control)
                    req->va.offset,     // Column 21: file offset (page offset within file)
                    req->offset);       // Column 22: log offset (page offset within log/zone)
    }
    cq_lock.unlock();
    fclose(fd);
    FILE* fd_gc = fopen(filename_gcreq.c_str(), "w");
    printf("Dumping %d GC requests\n", gc_reclaimed_log_size.size());
    for (auto size : gc_reclaimed_log_size) {
        fprintf(fd_gc, "%d ", size);
    }
    fprintf(fd_gc, "\n");
    for (auto time : gc_time) {
        fprintf(fd_gc, "%f ", time);
    }
    fprintf(fd_gc, "\n");
    fclose(fd_gc);
    printf("Dumping GC and Background Requests to file finished\n");
}

void NexFS::dump_inode_mappings_to_file(std::string filename) {
    FILE* fd = fopen(filename.c_str(), "w");
    if (fd == NULL) {
        printf("Error opening file %s\n", filename.c_str());
        return;
    }
    inode_map_lock.lock();
    for (int i = 0; i < all_inodes.size(); i++) {
        // printf("dumping file name %s\n", all_filenames[i].c_str());
        fprintf(fd, "%s, %d\n", all_filenames[i].c_str(), all_inodes[i]);
    }
    inode_map_lock.unlock();
    fclose(fd);
}

void NexFS::dump_all_requests_to_file(std::string filename) {
    FILE* fd = fopen(filename.c_str(), "w");
    if (fd == NULL) {
        printf("Error opening file %s\n", filename.c_str());
        return;
    }
    cq_lock.lock();
    for (auto req : all_completed_requests) {
        fprintf(fd, "%d %d %d %ld %ld %ld %ld %ld %ld %ld %d %d %d %u %d %d %d %d %d %d %u %d\n",
                    req->rw,
                    req->batch_page_size,
                    req->coalescing,
                    req->time_issued_cache - req->time_issued_posix,
                    req->time_issued_io - req->time_issued_cache,
                    req->time_issued_ssd - req->time_issued_io,
                    req->time_completed_io - req->time_issued_ssd,
                    req->time_completed_posix - req->time_completed_io,
                    req->time_issued_posix,
                    req->time_completed_posix,
                    req->category,
                    req->regenerated,
                    req->logid,
                    req->va.inode,
                    req->posix_queue_size,
                    req->io_queue_size,
                    req->is_gc_write,   // Column 17: is_gc_write flag
                    req->chl_id,        // Column 18: channel ID (-1 if cache hit)
                    req->chip_id,       // Column 19: die/chip ID (-1 if cache hit)
                    req->was_throttled, // Column 20: was_throttled flag (eZNS congestion control)
                    req->va.offset,     // Column 21: file offset (page offset within file)
                    req->offset);       // Column 22: log offset (page offset within log/zone)
    }
    cq_lock.unlock();
    fclose(fd);
}

void NexFS::dump_all_gc_requests_to_file(std::string filename) {
    FILE* fd = fopen(filename.c_str(), "w");
    if (fd == NULL) {
        printf("Error opening file %s\n", filename.c_str());
        return;
    }
    for (auto req : all_gc_requests) {
        fprintf(fd, "%d %ld %ld\n",
                    req->op,
                    req->time_request_issued,
                    req->time_request_completed);
    }
    fprintf(fd, "\n");
    fclose(fd);
}

void NexFS::dump_gc_times_to_file(std::string filename) {
    FILE* fd = fopen(filename.c_str(), "w");
    if (fd == NULL) {
        printf("Error opening file %s\n", filename.c_str());
        return;
    }
    fprintf(fd, "start_time ");
    for (long long time : NexFS::gc_start_time) {
        fprintf(fd, "%ld ", time);
    }
    fprintf(fd, "\n");
    fprintf(fd, "end_time ");
    for (long long time : NexFS::gc_end_time) {
        fprintf(fd, "%ld ", time);
    }
    fprintf(fd, "\n");
    fclose(fd);
}

void NexFS::dump_gc_writepage_metadata_to_file(std::string filename) {
    FILE* fd = fopen(filename.c_str(), "w");
    if (fd == NULL) {
        printf("Error opening file %s\n", filename.c_str());
        return;
    }
    printf("Dumping %lu GC write page metadata entries\n", gc_writepage_metadata.size());
    gc_writepage_metadata_lock.lock();
    for (auto& meta : gc_writepage_metadata) {
        fprintf(fd, "%u %u %d %ld %ld\n",
                meta.va.inode,
                meta.va.offset,
                meta.source_logid,
                meta.time_issued,
                meta.time_completed);
    }
    gc_writepage_metadata_lock.unlock();
    fclose(fd);
}

void NexFS::dump_gc_log_info_to_file(std::string filename) {
    FILE* fd = fopen(filename.c_str(), "w");
    if (fd == NULL) {
        printf("Error opening file %s\n", filename.c_str());
        return;
    }
    printf("Dumping %lu GC log info entries\n", gc_log_info.size());
    // Header: log_id, valid_page_ratio, valid_page_count, total_blocks_erased, total_capacity, gc_start_time, gc_end_time
    fprintf(fd, "log_id valid_page_ratio valid_page_count total_blocks_erased total_capacity gc_start_time gc_end_time\n");
    gc_log_info_lock.lock();
    for (auto& info : gc_log_info) {
        fprintf(fd, "%d %f %d %d %d %ld %ld\n",
                info.log_id,
                info.valid_page_ratio,
                info.valid_page_count,
                info.total_blocks_erased,
                info.total_capacity,
                info.gc_start_time,
                info.gc_end_time);
    }
    gc_log_info_lock.unlock();
    fclose(fd);
}

void periodic_sync_thread_func(int interval) {
    while (true) {
        std::this_thread::sleep_for(std::chrono::seconds(interval));
        NexFS::sync();
    }
}

void io_monitor_display_thread(std::string terminal_name) {
    while (true) {
        _iomonitor->display();
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}

void io_monitor_update_thread() {
    while (true) {
        _iomonitor->deque_and_update();
    }
}

// Misprediction handling (paper §3.3.1): every `interval` seconds, scan each
// file's recent demand vs its provisioned bandwidth and redirect mispredicted
// files to a wider/narrower tier (best-effort, no migration). Exits once the
// run's replay threads have finished (stop_flag).
void misprediction_scan_thread(int interval) {
    while (true) {
        std::this_thread::sleep_for(std::chrono::seconds(interval > 0 ? interval : 1));
        if (NexFS::stop_flag) break;
        NexFS::run_misprediction_scan();
    }
}

std::string NexFS::getBaselineName() {
    return _config->baseline_name;
}

std::thread time_count_thread1;

void NexFS::fsinit(ExperimentConfig* config) {
    EMULATE_FILE_PREFIX = config->EMULATE_FILE_PREFIX;
    USR_DIR = config->USR_DIR;
    BAD_BLOCK_FILE = config->BAD_BLOCK_FILE;
    EMULATE_SDF_ACCESS = config->EMULATE_SDF_ACCESS;
    
    NexFS::FREE_BLK_GC_RATIO_HIGHWATERM = config->gc_high_waterm;
    NexFS::FREE_BLK_GC_RATIO_LOWWATERM = config->gc_low_waterm;
    
    _inode_map = new INodeMap();
    // initalize a 4GB cache
    _cache = new LRUPageCache(config->data_cache_size, config->baseline_name);
    _inode_cache = new INodeCache();
    // #ifdef USE_NEXZONE 
    _ssd = new SSD(NUM_CHANNELS, NUM_DIES_PER_CHL, NUM_PLANES_PER_DIE, NUM_BLOCKS_PER_PLANE, MAX_ZONES);
    STOP_TIME = config->stop_time;
    // #endif
    _iomonitor = new IOMonitor(config->OUTPUT_CMD_TTY);
    if (_config->baseline_name == "ground_truth" || _config->baseline_name == "pretrained" || _config->baseline_name == "prediction" || _config->baseline_name == "prediction_nobw" ||_config->baseline_name == "prediction_noiso" ||_config->baseline_name == "prediction_noow" ||_config->baseline_name == "prediction_nosz" ||_config->baseline_name == "drifted") {
        _iomonitor->load_prediction(config->ground_truth_dir);
    }
    // _iomonitor->load_prediction(config->ground_truth_dir);
    display_thread = std::thread(&io_monitor_display_thread, config->OUTPUT_CMD_TTY);
    update_thread = std::thread(&io_monitor_update_thread);
    // // initialize IO thread
    for (int i = 0; i < config->num_bg_iosubmit_threads * 5; i++) {
        bg_io_threads.push_back(std::thread(&background_iosubmit_thread));
    }
    bg_io_threads.push_back(std::thread(&background_iosubmit_forblocked_thread));
    for (int i = 0; i < config->num_posix_iosubmit_threads * 3; i++) {
        // bg_io_threads.push_back(std::thread(&posix_iosubmit_thread));
        bg_io_threads.push_back(std::thread(&posix_read_thread));
        bg_io_threads.push_back(std::thread(&posix_write_thread));
    }
    // for (int i = 0; i < config->num_bg_iocomplete_threads; i++) {
    //     bg_io_threads.push_back(std::thread(&background_iocollect_thread));
    // }
    for (int i = 0; i < config->num_bg_iocomplete_threads; i++) {
        bg_io_threads.push_back(std::thread(&background_iocomplete_read_thread));
    }
    for (int i = 0; i < config->num_bg_iocomplete_threads * 3; i++) {
        bg_io_threads.push_back(std::thread(&background_iocomplete_write_thread));
    }
    
    if (config->baseline_name == "perfect_prediction") {
        // No GC thread for perfect_prediction baseline - GC is disabled
        printf("PERFECT_PREDICTION: GC thread disabled\n");
    } else if(config->baseline_name == "znsplus"){
        bg_io_threads.push_back(std::thread(&NexFS::background_gc_zns_plus_thread));
    } else {
        bg_io_threads.push_back(std::thread(&NexFS::background_gc_flush_thread));
    }
    periodic_sync_thread = std::thread(&periodic_sync_thread_func, config->periodic_sync_interval);
    time_count_thread1 = std::thread(&NexFS::time_count_thread);
    if (config->mispredict_enable) {
        bg_io_threads.push_back(std::thread(&misprediction_scan_thread, config->mispredict_interval));
        printf("MISPREDICT: handling enabled (alpha=%.2f, interval=%ds)\n",
               config->mispredict_threshold, config->mispredict_interval);
    }
    // bg_io_thread1 = std::thread(&background_io_thread);
    // bg_io_thread2 = std::thread(&background_io_thread);
    // io_thread.detach();
    // // initialize the inode map
    // insert the root node
    _inode_map->lock(0);
    INode* root = new INode();
    root->i_ino = 0;
    root->i_size = 0;
    root->i_nlink = 1;
    root->i_type = FileType::DIRECTORY;
    root->i_blocks_count = 0;
    // printf("persist inode!\n");
    // NexFS::persistInode(root, META_LOG_ID);
    // _inode_map->insert(0, addr);
    // printf("inserting inode to inode cache!\n");
    _inode_cache->insert(0, root);
    _inode_map->unlock(0);
    NexFS::createReadZone();
    // #endif
}

// void NexFS::bio_replay_init(ExperimentConfig* config) {
//     EMULATE_FILE_PREFIX = config->EMULATE_FILE_PREFIX;
//     USR_DIR = config->USR_DIR;
//     BAD_BLOCK_FILE = config->BAD_BLOCK_FILE;
//     EMULATE_SDF_ACCESS = config->EMULATE_SDF_ACCESS;
    
//     NexFS::FREE_BLK_GC_RATIO_HIGHWATERM = config->gc_high_waterm;
//     NexFS::FREE_BLK_GC_RATIO_LOWWATERM = config->gc_low_waterm;
    
//     // #ifdef USE_NEXZONE 
//     _inode_map = new INodeMap();
//     // this is only for the allocation scheme
//     _cache = new LRUPageCache(config->data_cache_size, config->baseline_name);
//     _inode_cache = new INodeCache();
//     _ssd = new SSD(NUM_CHANNELS, NUM_DIES_PER_CHL, NUM_PLANES_PER_DIE, NUM_BLOCKS_PER_PLANE, MAX_ZONES);
//     STOP_TIME = config->stop_time;
//     // #endif
//     _iomonitor = new IOMonitor(config->OUTPUT_CMD_TTY);
//     if (_config->baseline_name == "ground_truth") {
//         _iomonitor->load_prediction(config->ground_truth_dir);
//         printf("Loading ground truth prediction file %s\n", config->ground_truth_dir.c_str());
//     } else if (_config->baseline_name == "large_zone") {
//         printf("Running on the large zone setting.\n");
//     } else {
//         printf("Error: Unsupported baseline name %s\n", config->baseline_name.c_str());
//         exit(1);
//     }
//     // _iomonitor->load_prediction(config->ground_truth_dir);
//     display_thread = std::thread(&io_monitor_display_thread, config->OUTPUT_CMD_TTY);
//     update_thread = std::thread(&io_monitor_update_thread);
    
//     // // initialize IO thread
//     for (int i = 0; i < config->num_bg_iosubmit_threads; i++) {
//         bg_io_threads.push_back(std::thread(&background_iosubmit_replaybio_thread));
//     }
//     for (int i = 0; i < config->num_bg_iocomplete_threads; i++) {
//         bg_io_threads.push_back(std::thread(&background_iocomplete_read_replaybio_thread));
//     }
//     for (int i = 0; i < config->num_bg_iocomplete_threads; i++) {
//         bg_io_threads.push_back(std::thread(&background_iocomplete_write_replaybio_thread));
//     }
//     bg_io_threads.push_back(std::thread(&NexFS::background_gc_bio_thread));
//     time_count_thread1 = std::thread(&NexFS::time_count_thread);
//     _inode_map->lock(0);
//     INode* root = new INode();
//     root->i_ino = 0;
//     root->i_size = 0;
//     root->i_nlink = 1;
//     root->i_type = FileType::DIRECTORY;
//     root->i_blocks_count = 0;
//     // printf("persist inode!\n");
//     // NexFS::persistInode(root, META_LOG_ID);
//     // _inode_map->insert(0, addr);
//     // printf("inserting inode to inode cache!\n");
//     _inode_cache->insert(0, root);
//     _inode_map->unlock(0);
//     NexFS::createReadZone();
// }

double NexFS::getCacheHitRatio() {
    return _cache->getCacheHitRatio();
}

off_t NexFS::getCacheUsed() {
    return _cache->getCacheUsed();
};

std::vector<int> NexFS::get_clean_dirty_pages() {
    return _cache->get_clean_dirty_pages();
}

// FIXME: currently, we return the inode number as the fd for different processes
int NexFS::open(const char* path, int flags) {
    // traverse the path with a open flag
    _inode_map->lock(0);
    INode* root = NexFS::getINode(0);
    // split the path
    // // tprintf("Parsing Path: %s\n", path);
    std::vector<std::string> tokens;
    std::string token;
    std::istringstream tokenStream(path);
    while (std::getline(tokenStream, token, '/')) {
        tokens.push_back(token);
    }
    // traverse the path
    INode* current = root;
    if (tokens[0] != "") {
        // root directory
        printf("Not begin with root. %s\n", tokens[0].c_str());
    }
    assert(tokens[0] == "");
    for (unsigned int i = 0; i < tokens.size(); i++) {
        std::string token = tokens[i];
        // printf("DEBUG: searching for token: %s\n", token.c_str());
        if (i < tokens.size() - 2) {
            // it should be a directory
            assert(current->i_type == FileType::DIRECTORY);
            // get the inode number
            int ino = current->i_ino;
            // get the dentry
            FileData* dentry = NexFS::getDEntry(ino, tokens[i + 1]);
            if (dentry == nullptr) {
                FS_PRINT_ERROR("Directory not found.");
                exit(1);
            }
            // get the inode
            INode* inode = NexFS::getINode(dentry->inode_number);
            if (inode == nullptr) {
                FS_PRINT_ERROR("Inode not found.");
                exit(1);
            }
            _inode_map->unlock(current->i_ino);
            current = inode;
            _inode_map->lock(current->i_ino);
        } else if (i == tokens.size() - 2) {
            // it should be a directory
            assert(current->i_type == FileType::DIRECTORY);
            // get the inode number
            int ino = current->i_ino;
            // get the dentry
            FileData* dentry = NexFS::getDEntry(ino, tokens[i + 1]);
            if (dentry == nullptr) {
                // no data, need to create a new file
                // create a new inode
                INode* new_inode = new INode();
                new_inode->i_ino = _inode_map->get_free_inode();
                new_inode->i_size = 0;
                new_inode->i_nlink = 1;
                new_inode->i_type = FileType::FILE;
                new_inode->i_blocks_count = 0;
                // create the corresponding the dentry
                FileData* new_dentry = new FileData();
                strcpy(new_dentry->filename, tokens[i + 1].c_str());
                new_dentry->inode_number = new_inode->i_ino;
                new_dentry->file_type = FileType::FILE;
                // insert the dentry into the inode
                NexFS::insertFileData(ino, new_dentry);
                // insert the inode
                // NexFS::persistInode(new_inode, META_LOG_ID);
                // _inode_map->insert(new_inode->i_ino, addr);
                _inode_cache->insert(new_inode->i_ino, new_inode);
                // update the inode
                _inode_map->unlock(current->i_ino);
                current = new_inode;
                _inode_map->lock(current->i_ino);
                dentry = new_dentry;
            } else {
                // get the inode
                INode* inode = NexFS::getINode(dentry->inode_number);
                if (inode == nullptr) {
                    FS_PRINT_ERROR("Inode not found.");
                    exit(1);
                }
                _inode_map->unlock(current->i_ino);
                current = inode;
                _inode_map->lock(current->i_ino);
            }
        } else {
            // it should be a file
            assert(current->i_type == FileType::FILE);
            // update io monitor
            // _inode_map->unlock_shared(current->i_ino);
            // _inode_map->lock(current->i_ino);
            _iomonitor->open_cnt(current->i_ino);
            // Phase 1a: record open event for per-file ML telemetry so
            // first_open_time and the open_flags bitfield land in the CSV
            // for every baseline (not just perfect_prediction).
            update_file_stats_on_open(current->i_ino, flags,
                                      public_get_current_time_microseconds());
            _inode_map->unlock(current->i_ino);
            return current->i_ino;
        }
    }
    return -1;
}

bool NexFS::remove_file_bw(int fd) {
    return _cache->_allocScheme->rm_file_bw(fd);
};

bool NexFS::add_file_bw(int fd) {
    return _cache->_allocScheme->add_file_bw(fd);
};

void NexFS::unlink(int fd) {
    NexFS::unlinked_fds_lock.lock();
    NexFS::unlinked_fds.insert(fd);
    NexFS::unlinked_fds_lock.unlock();
    INode* inode = NexFS::getINode(fd);
    if (inode == nullptr) {
        FS_PRINT_ERROR("Unlink: Inode not found.");
        return;
    }
    if (inode->i_type != FileType::FILE) {
        FS_PRINT_ERROR("Unlink: Not a file.");
        return;
    }
    // lock the inode
    _inode_map->lock(fd);
    // make_invalid all the blocks (unlink path => from_overwrite=false so
    // these invalidations are NOT counted toward the file's overwrite_ratio)
    for (auto it = inode->i_dentry_map.begin(); it != inode->i_dentry_map.end(); it++) {
        // VirtAddress va = {(unsigned int) (inode->i_ino), (unsigned int) it->first};
        PhyAddress lba = it->second;
        if (!(lba.logid == 0 && lba.offset == 0)) {
            NexFS::markInvalid(lba.logid, lba.offset, /*from_overwrite=*/false);
        }
    }
    _inode_map->unlock(fd);
}


// Phase 1b: thin fadvise64 wrapper that records the bitfield via the io
// monitor profile and the per-file ML telemetry. `offset` and `len` are
// accepted for POSIX symmetry but the current allocation logic does not act
// on them; advice (the encoded bitfield) is the only ML-relevant input.
void NexFS::fadvise64(int fd, off_t offset, off_t len, int advice) {
    (void)offset;
    (void)len;
    INode* inode = NexFS::getINode(fd);
    if (inode == nullptr || inode->i_type != FileType::FILE) {
        return;
    }
    if (_iomonitor) {
        _iomonitor->set_fadvise_flags(fd, advice);
    }
    update_file_stats_on_fadvise(fd, advice);
}


void NexFS::readahead(int fd, int size, int offset) {
    INode* inode = NexFS::getINode(fd);
    if (inode == nullptr) {
        FS_PRINT_ERROR("Inode not found.");
    }
    if (inode->i_type != FileType::FILE) {
        FS_PRINT_ERROR("Not a file.");
    }
    // read the data
    int read_size = 0;
    int read_offset = offset;
    std::vector<IORequest*> on_the_fly_requests;
    while (read_size < size) {
        int block_id = read_offset / STORAGE_PAGE_SIZE;
        VirtAddress va = {(unsigned int) (inode->i_ino), (unsigned int) block_id};
        IORequest* req =  new IORequest(nullptr, FS_BLOCK_SIZE, 0, 0, 0, va, IOCallbackRead);
        NexFS::submit_posix_request(req);
        on_the_fly_requests.push_back(req);
        read_size += STORAGE_PAGE_SIZE;
        read_offset += STORAGE_PAGE_SIZE;
    }
}

int NexFS::read(int fd, char* buffer, int size, int offset, int ccoalescing = 1, int category = 0) {
    NexFS::unlinked_fds_lock.lock();
    if (NexFS::unlinked_fds.find(fd) != NexFS::unlinked_fds.end()) {
        NexFS::unlinked_fds_lock.unlock();
        return -1;
    }
    NexFS::unlinked_fds_lock.unlock();
    INode* inode = NexFS::getINode(fd);
    if (inode == nullptr) {
        // FS_PRINT_ERROR("Inode not found.");
        return -1;
    }
    if (inode->i_type != FileType::FILE) {
        // FS_PRINT_ERROR("Not a file.");
        return -1;
    }

    // Phase 1e: per-file ML telemetry runs for every baseline now (the
    // perfect_prediction-only gate was removed so dataset/feature drift
    // experiments can collect from any run).
    update_file_stats_on_read(fd, size, offset);

    const int MAX_BATCH_SIZE = 2;  // Maximum pages per batch
    int total_pages = (size + STORAGE_PAGE_SIZE - 1) / STORAGE_PAGE_SIZE;
    int read_size = 0;
    int read_offset = offset;
    long long first_issue_time = 0;
    long long last_return_time = 0;
    int batch_cnt = 0;

    // Process pages in batches of up to MAX_BATCH_SIZE
    while (read_size < size) {
        std::vector<IORequest*> batch_requests;
        int batch_page_count = 0;

        // Submit up to MAX_BATCH_SIZE pages in this batch
        while (read_size < size && batch_page_count < MAX_BATCH_SIZE) {
            int block_id = read_offset / STORAGE_PAGE_SIZE;
            VirtAddress va = {(unsigned int) (inode->i_ino), (unsigned int) block_id};
            IORequest* req = new IORequest(buffer + read_size, FS_BLOCK_SIZE, 0, 0, 0, va, IOCallbackRead);
            req->category = category;
            req->batch_page_size = total_pages;
            if (first_issue_time == 0) {
                first_issue_time = req->time_issued_posix;
            }
            req->batch_id = batch_cnt++;
            req->issue_posix();

            // Fast path: check cache inline to avoid posix_queue wait.
            // readPage only takes a shared lock so it is safe from any thread.
            // On hit we complete the request immediately; on miss we fall back
            // to the posix_queue where the worker handles it from scratch.
            if (_cache->readPage(req->va, req->buffer)) {
                req->issue_cache();
                req->issue_io();
                req->issue_ssd();
                req->complete_io();
                io_completion_queue.insert(req->id, req);
            } else {
                NexFS::submit_posix_request(req);
            }
            batch_requests.push_back(req);

            read_size += STORAGE_PAGE_SIZE;
            read_offset += STORAGE_PAGE_SIZE;
            batch_page_count++;
        }

        // Wait for all requests in this batch to complete before starting next batch
        for (auto req : batch_requests) {
            NexFS::wait_for_io_completion(req->id);
            last_return_time = req->complete_posix();
        }

        // Record completed requests for this batch
        for (auto req : batch_requests) {
            req->set_batch_size(batch_page_count);
            req->coalescing = ccoalescing;
            _iomonitor->record_read_op_async(fd, FS_BLOCK_SIZE, 1,
                    (req->time_issued_io - req->time_issued_posix) / ccoalescing,
                    (req->time_completed_io - req->time_issued_io) / ccoalescing,
                    (req->time_completed_posix - req->time_completed_io) / ccoalescing);
            cq_lock.lock();
            all_completed_requests.emplace_back(req);
            cq_lock.unlock();
        }
    }

    // printf("Read Size: %d\n", read_size);
    return read_size;
}

int NexFS::write(int fd, char* buffer, int size, int offset, int category = 0) {
    INode* inode = NexFS::getINode(fd);
    if (inode == nullptr) {
        FS_PRINT_ERROR("Inode not found.");
        return -1;
    }

    if (inode->i_type != FileType::FILE) {
        // FS_PRINT_ERROR("Not a file.");
        return -1;
    }

    // Phase 1e: telemetry runs for every baseline.
    update_file_stats_on_write(fd, size, offset);

    // write the data
    int write_size = 0;
    int write_offset = offset;
    std::vector<IORequest*> on_the_fly_requests;
    long long first_issue_time = 0;
    long long last_return_time = 0;
    std::vector<long long> cache_issued_times;
    std::vector<long long> io_issued_times;
    std::vector<long long> ssd_issued_times;
    std::vector<long long> io_completed_times;
    while (write_size < size) {
        int block_id = write_offset / STORAGE_PAGE_SIZE;
        // int block_offset = write_offset % BLOCK_SIZE;
        // int write_bytes = std::min(BLOCK_SIZE, size - write_size);
        VirtAddress va = {(unsigned int) (inode->i_ino), (unsigned int) block_id};
        // PhyAddress addr = NexFS::getBlockAddress(va.inode, va.offset);
        // PhyAddress addr = inode->i_blocks[block_id];
        
        IORequest* req =  new IORequest(buffer + write_size, FS_BLOCK_SIZE, 1, 0, 0, va, IOCallbackRead);
        req->category = category;
        if (first_issue_time == 0) {
            first_issue_time = req->time_issued_posix;
        }
        // printf("W Submitting IO Request for va: %d %d, buffer:\n", req->va.inode, req->va.offset, buffer + write_size);
        // req->time_issued_posix = time(NULL);
        NexFS::submit_posix_request(req);
        NexFS::wait_for_io_completion(req->id);
        req->set_batch_size(1);
        req->complete_posix();
        cq_lock.lock();
        all_completed_requests.emplace_back(req);
        cq_lock.unlock();
        // printf("DEBUG: Inserting write request to completion queue write size %d, batch size %d\n", write_size, req->batch_page_size);
        _iomonitor->record_write_op_async(fd, FS_BLOCK_SIZE, req->time_completed_posix - req->time_issued_posix,
            (req->time_issued_io - req->time_issued_posix), 
            (req->time_completed_io - req->time_issued_io),
            (req->time_completed_posix - req->time_completed_io));
        // on_the_fly_requests.push_back(req);
        // _cache->writePage(va, buffer + write_size);
        // _iomonitor->inc_write_iops(fd);
        write_size += STORAGE_PAGE_SIZE;
        write_offset += STORAGE_PAGE_SIZE;
    }
    
    if (offset + size > inode->i_size) {
        inode->i_size = offset + size;
    }

    bool unlinked = false;
    unlinked_fds_lock.lock();
    if (unlinked_fds.find(fd) != unlinked_fds.end()) {
        // printf("writing to unlinked file\n");
        unlinked = true;
    }
    unlinked_fds_lock.unlock();

    if (unlinked) {
        NexFS::unlink(fd);
    }

    // to ensure consistency, we update the metadata after the data
    // _inode_map->lock(fd);
    // NexFS::persistInode(inode, META_LOG_ID);
    // _inode_map->unlock(fd);
    return write_size;
}


int NexFS::read_bio(int fd, char* buffer, int size, int offset, int ccoalescing = 1, int category = 0) {
    NexFS::unlinked_fds_lock.lock();
    if (NexFS::unlinked_fds.find(fd) != NexFS::unlinked_fds.end()) {
        NexFS::unlinked_fds_lock.unlock();
        return -1;
    }
    NexFS::unlinked_fds_lock.unlock();
    INode* inode = NexFS::getINode(fd);
    if (inode == nullptr) {
        return -1;
    }
    if (inode->i_type != FileType::FILE) {
        return -1;
    }
    int read_size = 0;
    int read_offset = offset;
    std::vector<IORequest*> on_the_fly_requests;
    long long first_issue_time = 0;
    long long last_return_time = 0;
    std::vector<long long> cache_issued_times;
    std::vector<long long> io_issued_times;
    std::vector<long long> ssd_issued_times;
    std::vector<long long> io_completed_times;
    int batch_cnt = 0;
    while (read_size < size) {
        int block_id = read_offset / STORAGE_PAGE_SIZE;
        VirtAddress va = {(unsigned int) (inode->i_ino), (unsigned int) block_id};
        IORequest* req =  new IORequest(buffer + read_size, FS_BLOCK_SIZE, 0, 0, 0, va, IOCallbackRead);
        req->category = category;
        req->batch_page_size = size / STORAGE_PAGE_SIZE + 1;
        if (first_issue_time == 0) {
            first_issue_time = req->time_issued_posix;
        }
        req->batch_id = batch_cnt++;
        req->issue_posix();
        // NexFS::submit_posix_request(req);
        NexFS::submit_io_request(req);
        on_the_fly_requests.push_back(req);
        read_size += STORAGE_PAGE_SIZE;
        read_offset += STORAGE_PAGE_SIZE;
    }
    for (auto req : on_the_fly_requests) {
        NexFS::wait_for_io_completion(req->id);
        last_return_time = req->complete_posix();
    }
    bool inserted = false;
    for (auto req : on_the_fly_requests) {
        req->set_batch_size(size / STORAGE_PAGE_SIZE + 1);
        req->coalescing = ccoalescing;
        _iomonitor->record_read_op_async(fd, FS_BLOCK_SIZE, 1,
                (req->time_issued_io - req->time_issued_posix) / ccoalescing, 
                (req->time_completed_io - req->time_issued_io) / ccoalescing,
                (req->time_completed_posix - req->time_completed_io) / ccoalescing);
        // if (!inserted) {
            // inserted = true;
        cq_lock.lock();
        all_completed_requests.emplace_back(req);
        cq_lock.unlock();
    }
    return read_size;
}

int NexFS::write_bio(int fd, char* buffer, int size, int offset, int category = 0) {
    INode* inode = NexFS::getINode(fd);
    if (inode == nullptr) {
        FS_PRINT_ERROR("Inode not found.");
        return -1;
    }

    if (inode->i_type != FileType::FILE) {
        // FS_PRINT_ERROR("Not a file.");
        return -1;
    }

    // write the data
    int write_size = 0;
    int write_offset = offset;
    std::vector<IORequest*> on_the_fly_requests;
    long long first_issue_time = 0;
    long long last_return_time = 0;
    std::vector<long long> cache_issued_times;
    std::vector<long long> io_issued_times;
    std::vector<long long> ssd_issued_times;
    std::vector<long long> io_completed_times;
    while (write_size < size) {
        int block_id = write_offset / STORAGE_PAGE_SIZE;
        // int block_offset = write_offset % BLOCK_SIZE;
        // int write_bytes = std::min(BLOCK_SIZE, size - write_size);
        VirtAddress va = {(unsigned int) (inode->i_ino), (unsigned int) block_id};
        // PhyAddress addr = NexFS::getBlockAddress(va.inode, va.offset);
        // PhyAddress addr = inode->i_blocks[block_id];
        
        IORequest* req =  new IORequest(buffer + write_size, FS_BLOCK_SIZE, 1, 0, 0, va, IOCallbackWriteUpdOnly);
        req->category = category;
        if (first_issue_time == 0) {
            first_issue_time = req->time_issued_posix;
        }
        // printf("W Submitting IO Request for va: %d %d, buffer:\n", req->va.inode, req->va.offset, buffer + write_size);
        // req->time_issued_posix = time(NULL);
        NexFS::submit_io_request(req);
        NexFS::wait_for_io_completion(req->id);
        req->set_batch_size(1);
        req->complete_posix();
        cq_lock.lock();
        all_completed_requests.emplace_back(req);
        cq_lock.unlock();
        // printf("DEBUG: Inserting write request to completion queue write size %d, batch size %d\n", write_size, req->batch_page_size);
        _iomonitor->record_write_op_async(fd, FS_BLOCK_SIZE, req->time_completed_posix - req->time_issued_posix,
            (req->time_issued_io - req->time_issued_posix), 
            (req->time_completed_io - req->time_issued_io),
            (req->time_completed_posix - req->time_completed_io));
        // on_the_fly_requests.push_back(req);
        // _cache->writePage(va, buffer + write_size);
        // _iomonitor->inc_write_iops(fd);
        write_size += STORAGE_PAGE_SIZE;
        write_offset += STORAGE_PAGE_SIZE;
    }
    
    if (offset + size > inode->i_size) {
        inode->i_size = offset + size;
    }

    bool unlinked = false;
    unlinked_fds_lock.lock();
    if (unlinked_fds.find(fd) != unlinked_fds.end()) {
        // printf("writing to unlinked file\n");
        unlinked = true;
    }
    unlinked_fds_lock.unlock();

    if (unlinked) {
        NexFS::unlink(fd);
    }

    // to ensure consistency, we update the metadata after the data
    // _inode_map->lock(fd);
    // NexFS::persistInode(inode, META_LOG_ID);
    // _inode_map->unlock(fd);
    return write_size;
}

void NexFS::sync() {
    _cache->sync();
}

void NexFS::drop_page_cache() {
    // _cache->drop();
}

void NexFS::updateMapping(VirtAddress va, PhyAddress lba) {
    // printf("Updating Mapping for va: %d %d, lba: %d %d\n", va.inode, va.offset, lba.logid, lba.offset);
    NexFS::updateBlockAddress(va.inode, va.offset, lba);
    // assert(NexFS::getBlockAddress(va.inode, va.offset).logid == lba.logid);
    NexFS::unlinked_fds_lock.lock();
    if (NexFS::unlinked_fds.find((int)(va.inode)) != NexFS::unlinked_fds.end()) {
        // printf("Online Marking invalid for va: %d %d\n", va.inode, va.offset);
        // unlink cleanup => not an overwrite
        NexFS::markInvalid(lba.logid, lba.offset, /*from_overwrite=*/false);
    }
    NexFS::unlinked_fds_lock.unlock();
}

#endif