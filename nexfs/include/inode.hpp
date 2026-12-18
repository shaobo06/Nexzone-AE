#ifndef INODE_H
#define INODE_H

#include <vector>
#include <mutex>
#include <shared_mutex>

#include <include/iomonitor.hpp>
#include <include/dentry.hpp>
#include <include/zone/zone.hpp>
// #include <include/utils.hpp>
#include <iostream>
#include <unordered_set>

#define INLINE_INODE_NUM 8
#define INLINE_ADDR_NUM 256

#define FIRST_LEVEL_LENGTH 256
#define SECOND_LEVEL_LENGTH 251

#define INBLOCK_FILEDATA_CNT 32
#define INBLOCK_DATA_POINTER_CNT 512
#define INDIRECT_POINTER_CNT 1024
#define STORAGE_PAGE_SIZE 16384
#define FS_PAGE_SIZE 4096

#define TMP_META_LOG_ID 0

using namespace zone;


namespace NexFS {
    /* Thread-Safety: Protected by a read/write lock */
    /* aligned to 4KB */

    class INode;

    class IORequest;

    void IOCallbackWrite(IORequest* req, unsigned int offset);
    void IOCallbackWriteUpdOnly(IORequest* req, unsigned int offset);

    void IOCallbackRead(IORequest* req, unsigned int offset);

    void InodeCallbackWrite(IORequest* req, unsigned int offset);

    void InodeCallbackRead(IORequest* req, unsigned int offset);

    void IOCallbackWriteCache(IORequest* req, unsigned int offset);

    class INodeCache;

    void markInvalid(int logid, int offset, bool from_overwrite = true);

    int appendtoLog(int logid, char* buffer, int size, int uid);

    void updateReverseMapping(int logId, PhyAddress addr, VirtAddress va);

    bool readfromLog(int logId, char* buffer, int size, int offset, int uid, bool regenerated);

    void updateLogProfile(int logId, int size, int latency, int offset, int rw);

    void updateReadCompleteLog(int logId, int latency);

    void reqCompleteLog(int logId);

    void writeReqCompleteLog(int logId);

    bool checkLogGC(int logId);

    // Get channel and die IDs for a given log and offset
    // Returns {-1, -1} if log is invalid or has no zone
    std::pair<int, int> getChannelDieForLogOffset(int logId, int offset);

    // Inode Number -> LogAddress
    class INodeMap {
        /* inode map */
        std::unordered_map<int, PhyAddress> inode_map;
        std::unordered_map<PhyAddress, int> inode_reverse_map;
        std::unordered_map<int, std::shared_timed_mutex*> inode_lock_ma;
        std::vector<int> inode_numbers;
        std::vector<int> free_inodes;
        int last_free_inode;
        // a read_write lock
        std::shared_timed_mutex inode_map_lock;

        public:
            INodeMap() { 
                last_free_inode = 1;
            }
            ~INodeMap() {}
            void insert(int ino, PhyAddress logid) {
                std::unique_lock<std::shared_timed_mutex> lock(inode_map_lock);
                inode_map[ino] = logid;
                inode_reverse_map[logid] = ino;
                inode_numbers.push_back(ino);
            }
            bool get(int ino, PhyAddress& logid) {
                std::shared_lock<std::shared_timed_mutex> lock(inode_map_lock);
                bool found = inode_map.find(ino) != inode_map.end();
                if (found) {
                    logid = inode_map[ino];
                }
                return found;
            }
            int get_reverse(PhyAddress logid) {
                std::shared_lock<std::shared_timed_mutex> lock(inode_map_lock);
                if (inode_reverse_map.find(logid) == inode_reverse_map.end()) {
                    return -1;
                }
                return inode_reverse_map[logid];
            }
            void erase(int ino) {
                std::unique_lock<std::shared_timed_mutex> lock(inode_map_lock);
                auto it = inode_map.find(ino);
                inode_reverse_map.erase(it->second);
                inode_map.erase(ino);
                auto it1 = inode_numbers.begin();
                while (it1 != inode_numbers.end()) {
                    if (*it1 == ino) {
                        inode_numbers.erase(it1);
                        break;
                    }
                    it1++;
                }
            }
            
            void clear() {
                std::unique_lock<std::shared_timed_mutex> lock(inode_map_lock);
                inode_reverse_map.clear();
                inode_map.clear();
                inode_numbers.clear();
            }

            void lock_shared(int ino) {
                inode_map_lock.lock();
                if(inode_lock_ma.find(ino) == inode_lock_ma.end()) {
                    inode_lock_ma[ino] = new std::shared_timed_mutex();
                }
                inode_map_lock.unlock();
                inode_lock_ma[ino]->lock_shared();
            }

            void lock(int ino) {
                inode_map_lock.lock();
                if (inode_lock_ma.find(ino) == inode_lock_ma.end()) {
                    inode_lock_ma[ino] = new std::shared_timed_mutex();
                }
                inode_map_lock.unlock();
                inode_lock_ma[ino]->lock();
            }

            void unlock(int ino) {
                inode_map_lock.lock();
                if(inode_lock_ma.find(ino) == inode_lock_ma.end()) {
                    inode_lock_ma[ino] = new std::shared_timed_mutex();
                }
                inode_map_lock.unlock();
                inode_lock_ma[ino]->unlock();
            }

            void unlock_shared(int ino) {
                inode_map_lock.lock();
                if(inode_lock_ma.find(ino) == inode_lock_ma.end()) {
                    inode_lock_ma[ino] = new std::shared_timed_mutex();
                }
                inode_map_lock.unlock();
                inode_lock_ma[ino]->unlock_shared();
            }
            
            void persist(INode* inode, unsigned int inode_id, unsigned int logid);

            int get_free_inode() {
                std::unique_lock<std::shared_timed_mutex> lock(inode_map_lock);
                if (free_inodes.size() == 0) {
                    return last_free_inode++;
                }
                int ino = free_inodes.back();
                free_inodes.pop_back();
                return ino;
            }

    };

    class INode {
    public:
        /* inode for each file */
        int i_ino;      /* inode number */
        int i_size;     /* file size in bytes */
        int i_nlink;    /* number of links */
        NexFS::FileType i_type;     /* file type, 0 - file, 1 - directory */
        int i_blocks_count;  /* number of data blocks */
        union {
            FileData i_data[8];  /* inline file data (1KB) */
            PhyAddress i_blocks[256]; /* block addresses */
        };
        int i_dentry_ids[256]; /* dentry / physical pointer */
        int i_indirect_pointer_id[251]; /* indirect pointer */
        // until here, this is 4KB aligned
        // these are in-memory data structures
        std::unordered_map<unsigned int, PhyAddress> i_dentry_map; /* dentry id -> inode number */
        // std::shared_timed_mutex inode_lock;  /* read/write lock */
    };
    
    class IORequest;
    typedef void (*IOCallback)(IORequest*, unsigned int);

    std::atomic<long long> io_request_id;

    class IORequest {
    public:
        char* buffer;
        int size;
        int rw; // 0 - read, 1 - write
        int logid;
        int offset;
        VirtAddress va;
        IOCallback callback;
        bool async;
        bool success;
        bool created_on_the_fly;
        bool assigned_issue_time;
        int batch_page_size;
        int batch_id;
        int id;
        int coalescing;
        int category;

        int posix_queue_size;
        int io_queue_size;

        long long time_issued_posix;
        long long time_issued_cache;
        long long time_issued_io;
        long long time_issued_ssd;
        long long time_completed_io;
        long long time_completed_posix;

        bool regenerated = false;
        bool is_gc_write = false;  // True if this write is from GC (garbage collection)

        int chl_id = -1;   // Channel ID (-1 means cache hit or not assigned)
        int chip_id = -1;  // Die/Chip ID (-1 means cache hit or not assigned)

        bool was_throttled = false;  // True if request was ever throttled by congestion control (eZNS)

        IORequest(char* buffer, int size, int rw, int logid, int offset, VirtAddress va, IOCallback callback, bool async = false) {
            this->id = io_request_id.fetch_add(1);
            this->buffer = buffer;
            this->size = size;
            this->rw = rw;
            this->logid = logid;
            this->offset = offset;
            this->va = va;
            this->callback = callback;
            this->async = async;
            this->time_issued_posix = get_current_time_microseconds(); // Record the time when the request is created
            this->success = true;
            this->created_on_the_fly = false;
            this->assigned_issue_time = false;
            this->coalescing = 1;
            this->posix_queue_size = 0;
            this->io_queue_size = 0;
            this->is_gc_write = false;
        };

        long long issue_posix() {
            this->time_issued_posix = get_current_time_microseconds(); // Record the time when the request is created
            return this->time_issued_posix;
        }

        long long issue_cache() {
            this->time_issued_cache = get_current_time_microseconds(); // Record the time when the 
            return this->time_issued_cache;
            // cache I/O is issued
        }
        long long issue_io() {
            this->time_issued_io = get_current_time_microseconds(); // Record the time when the I/
            return this->time_issued_io;
            // O is issued
        }
        long long issue_ssd() {
            this->time_issued_ssd = get_current_time_microseconds(); 
            return this->time_issued_ssd;
            // Record the time when the SSD I/O is issued
        }

        void complete_io() {
            this->time_completed_io = get_current_time_microseconds(); // Record the time when the I/O is completed
        }

        long long complete_posix() {
            this->time_completed_posix = get_current_time_microseconds(); // Record the time when the POSIX I/O is completed
            return this->time_completed_posix;
        }

        void set_batch_size(int n) {
            this->batch_page_size = n;
        }

        

    private:
        long long get_current_time_microseconds() {
            auto now = std::chrono::system_clock::now();
            auto duration = std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch());
            return duration.count();
        }
    };

    long long public_get_current_time_microseconds() {
            auto now = std::chrono::system_clock::now();
            auto duration = std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch());
            return duration.count();
        }

    class INodeCache {
    public:
        CTSL::HashMap<int, INode*> inode_cache;
        // std::shared_timed_mutex inode_cache_lock;
        INodeCache() {};
        ~INodeCache() {};
        void insert(int ino, INode* inode) {
            // std::unique_lock<std::shared_timed_mutex> lock(inode_cache_lock);
            inode_cache.insert(ino, inode);
        };
        INode* get(int ino) {
            // std::shared_lock<std::shared_timed_mutex> lock(inode_cache_lock);
            INode* inode = nullptr;
            inode_cache.find(ino, inode);
            return inode;
        };
        void erase(int ino) {
            // std::unique_lock<std::shared_timed_mutex> lock(inode_cache_lock);
            inode_cache.erase(ino);
        };
        void clear() {
            // std::unique_lock<std::shared_timed_mutex> lock(inode_cache_lock);
            inode_cache.clear();
        };
    };

    void submit_posix_request(IORequest* req);
    void submit_io_request(IORequest* req);
    void wait_for_io_completion(long long id);

    #define INODE_VA_OFFSET 1UL << 30

    class LRUPageCache;
    class AllocationScheme;

    INodeMap* _inode_map = nullptr;
    LRUPageCache* _cache = nullptr;
    INodeCache* _inode_cache = nullptr;
    SSD* _ssd = nullptr;
    IOMonitor* _iomonitor = nullptr;

    int getFileAllocation(int inodeid, int biza_cnt);

    // Misprediction handling (paper §3.3.1): periodic demand scan + end-of-run
    // summary. Defined in pagecache.hpp; delegate to _cache->_allocScheme.
    void run_misprediction_scan();
    void print_mispredict_summary();


    
    //TODO add the hierarchical INode stuff
    INode* getINode(int ino) {
        // printf("get inode %d from cache.\n", ino);
        INode* inode = _inode_cache->get(ino);
        assert(inode != nullptr);
        // printf("got result in cache.\n");
        // if (inode == nullptr) {
        //     // printf("not in cache. gettingt from inodemap.\n");
        //     PhyAddress logid;
        //     // currently, we assume inode map is always in memory (Small Memory Overhead of InodeNum * 8 Bytes)
        //     _inode_map->get(ino, logid);
        //     // printf("got in inodemap.\n");
        //     // read from the disk
        //     assert(STORAGE_PAGE_SIZE == 16384);
        //     assert(FS_PAGE_SIZE == 4096);
        //     char* buffer = new char[4 * sizeof(INode)];
        //     VirtAddress va = {INODE_VA_OFFSET, (unsigned int)ino};
        //     printf("Reading Inode %d from logid %lu offset %lu\n", ino, logid.logid, logid.offset);
        //     IORequest* req = new IORequest(buffer, STORAGE_PAGE_SIZE, 0, logid.logid, logid.offset, va, IOCallbackRead);
        //     submit_io_request(req);
        //     wait_for_io_completion(req->id);
        //     // delete req;
        //     for (int i = 0; i < 4; i++) {
        //         INode* new_inode = new INode();
        //         memcpy(new_inode, buffer + i * sizeof(INode), sizeof(INode));
        //         PhyAddress addr = {logid.logid, (logid.offset & ((unsigned int)(-1 << 2))) + i};
        //         int inodeid = _inode_map->get_reverse(addr);
        //         if (inodeid != -1) {
        //             _inode_cache->insert(inodeid, new_inode);
        //         }
        //         if (inodeid == ino) {
        //             inode = new_inode;
        //         }
        //     }
        // }
        return inode;
    };

    FileData* getDEntry(int ino, std::string filename) {
        INode* inode = getINode(ino);
        FileData* dentry = nullptr;
        for (int i = 0; i < inode->i_blocks_count; i++) {
            if (std::string(inode->i_data[i].filename) == filename) {
                dentry = &inode->i_data[i];
                return dentry;
            }
            if (i >= INLINE_INODE_NUM) {
                break;
            }
        }
        if (inode->i_blocks_count <= INLINE_INODE_NUM) {
            return nullptr;
        }
        for (int i = INLINE_INODE_NUM; i < inode->i_blocks_count; i += INBLOCK_FILEDATA_CNT) {
            int dentry_id = (int) ((i - INLINE_INODE_NUM) / INBLOCK_FILEDATA_CNT);
            if (dentry_id >= FIRST_LEVEL_LENGTH) {
                break;
            }
            int inode_num = inode->i_dentry_ids[dentry_id];
            FileDataBlock* nexblock = (FileDataBlock*)getINode(inode_num);
            for (int j = 0; j < INBLOCK_FILEDATA_CNT; j++) {
                if (i + j >= inode->i_blocks_count) {
                    break;
                }
                if (std::string(nexblock->file_data_blocks[j].filename) == filename) {
                    dentry = &nexblock->file_data_blocks[j];
                    return dentry;
                }
            }
        }
        if (inode->i_blocks_count <= INLINE_INODE_NUM + FIRST_LEVEL_LENGTH * INBLOCK_FILEDATA_CNT) {
            return nullptr;
        }
        for (int i = INLINE_INODE_NUM + FIRST_LEVEL_LENGTH * INBLOCK_FILEDATA_CNT; i < inode->i_blocks_count; i += INDIRECT_POINTER_CNT * INBLOCK_FILEDATA_CNT) {
            int dentry_id = (int) ((i - INLINE_INODE_NUM - FIRST_LEVEL_LENGTH * INBLOCK_FILEDATA_CNT) / (INDIRECT_POINTER_CNT * INBLOCK_FILEDATA_CNT));
            if (dentry_id >= SECOND_LEVEL_LENGTH) {
                break;
            }
            int inode_num = inode->i_indirect_pointer_id[dentry_id];
            IndirectPointerBlock* nexindblock = (IndirectPointerBlock*)getINode(inode_num);
            for (int j = 0; j < INDIRECT_POINTER_CNT; j++) {
                if (i + j * INBLOCK_FILEDATA_CNT >= inode->i_blocks_count) {
                    break;
                }
                inode_num = nexindblock->data_block_ids[j];
                FileDataBlock* nexblock = (FileDataBlock*)getINode(inode_num);
                for (int k = 0; k < INBLOCK_FILEDATA_CNT; k++) {
                    if (i + j * INBLOCK_FILEDATA_CNT + k >= inode->i_blocks_count) {
                        break;
                    }
                    if (std::string(nexblock->file_data_blocks[k].filename) == filename) {
                        dentry = &nexblock->file_data_blocks[k];
                        return dentry;
                    }
                }
            }
        }
        return nullptr;
    };

    PhyAddress onlineGetReadAddress(int ino);

    PhyAddress getBlockAddress(int ino, unsigned int block_id) {
        // printf("DEBUG: get block address %d %d\n", ino, block_id);
        INode* inode = getINode(ino);
        if (block_id >= inode->i_blocks_count) {
            // std::cout << "ERROR INODE: in get block addr Block id out of range." << std::endl;
            return onlineGetReadAddress(ino);
        }
        if (inode->i_dentry_map.find(block_id) != inode->i_dentry_map.end()) {
            return inode->i_dentry_map[block_id];
        } else {
            // Block not in dentry_map - use read zone with proper channel distribution
            // printf("DEBUG: get block address %d %d not in dentry_map, using read zone\n", ino, block_id);
            return onlineGetReadAddress(ino);
        }
        // if (block_id < INLINE_ADDR_NUM) {
        //     return inode->i_blocks[block_id];
        // } else if (block_id < INLINE_ADDR_NUM + FIRST_LEVEL_LENGTH * INBLOCK_DATA_POINTER_CNT) {
        //     int dentry_id = (block_id - INLINE_ADDR_NUM) / INBLOCK_DATA_POINTER_CNT;
        //     int dentry_offset = (block_id - INLINE_ADDR_NUM) % INBLOCK_DATA_POINTER_CNT;
        //     int inode_num = inode->i_dentry_ids[dentry_id];
        //     // printf("DEBUG: reading 1st level block %d\n", inode_num);
        //     DataPointerBlock* nexblock = (DataPointerBlock*)getINode(inode_num);
        //     // printf("DEBUG: 1st block address is %d %d\n", nexblock->data_blocks[dentry_offset].logid, nexblock->data_blocks[dentry_offset].offset);
        //     return nexblock->data_blocks[dentry_offset];
        // } else if (block_id < INLINE_ADDR_NUM + FIRST_LEVEL_LENGTH * INBLOCK_DATA_POINTER_CNT + SECOND_LEVEL_LENGTH * INDIRECT_POINTER_CNT * INBLOCK_DATA_POINTER_CNT) {
        //     int dentry_id = (block_id - INLINE_ADDR_NUM - FIRST_LEVEL_LENGTH * INBLOCK_DATA_POINTER_CNT) / (INDIRECT_POINTER_CNT * INBLOCK_DATA_POINTER_CNT);
        //     int dentry_offset = (block_id - INLINE_ADDR_NUM - FIRST_LEVEL_LENGTH * INBLOCK_DATA_POINTER_CNT) % (INDIRECT_POINTER_CNT * INBLOCK_DATA_POINTER_CNT);
        //     int inode_num = inode->i_indirect_pointer_id[dentry_id];
        //     IndirectPointerBlock* nexindblock = (IndirectPointerBlock*)getINode(inode_num);
        //     DataPointerBlock* nexblock = (DataPointerBlock*)getINode(nexindblock->data_block_ids[(int) (dentry_offset / INBLOCK_DATA_POINTER_CNT)]);
        //     return nexblock->data_blocks[dentry_offset % INBLOCK_DATA_POINTER_CNT];
        // } else {
        //     std::cout << "ERROR INODE: allocated Block id out of range." << std::endl;
        //     return {0, 0};
        // }
    };

    bool insertFileData(int ino, FileData* dentry) {
        INode* inode = getINode(ino);
        if (inode->i_blocks_count < INLINE_INODE_NUM) {
            // printf("DEBUG: Inserting file data inline %s %d\n", dentry->filename, dentry->inode_number);
            inode->i_data[inode->i_blocks_count] = *dentry;
            inode->i_blocks_count++;
            return true;
        } else if (inode->i_blocks_count < INLINE_INODE_NUM + FIRST_LEVEL_LENGTH * INBLOCK_FILEDATA_CNT) {
            // printf("DEBUG: Inserting file data 1st level %s %d\n", dentry->filename, dentry->inode_number);
            int dentry_id = (inode->i_blocks_count - INLINE_INODE_NUM) / INBLOCK_FILEDATA_CNT;
            int dentry_offset = (inode->i_blocks_count - INLINE_INODE_NUM) % INBLOCK_FILEDATA_CNT;
            // printf("DEBUG: Dentry ID: %d, Dentry Offset: %d\n", dentry_id, dentry_offset);
            if (dentry_offset == 0) {
                int inode_num = _inode_map->get_free_inode();
                FileDataBlock* nexblock = new FileDataBlock();
                _inode_cache->insert(inode_num, (INode*)nexblock);
                inode->i_dentry_ids[dentry_id] = inode_num;
                // printf("DEBUG: New Inode Number: %d, at dentry_id: %d\n", inode_num, dentry_id);
            }
            FileDataBlock* nexblock = (FileDataBlock*)getINode(inode->i_dentry_ids[dentry_id]);
            nexblock->file_data_blocks[dentry_offset] = *dentry;
            inode->i_blocks_count++;
            return true;
        } else if (inode->i_blocks_count < INLINE_INODE_NUM + FIRST_LEVEL_LENGTH * INBLOCK_FILEDATA_CNT + SECOND_LEVEL_LENGTH * INDIRECT_POINTER_CNT * INBLOCK_FILEDATA_CNT) {
            // printf("DEBUG: Inserting file data 2nd level %s %d\n", dentry->filename, dentry->inode_number); 
            int dentry_id = (inode->i_blocks_count - INLINE_INODE_NUM - FIRST_LEVEL_LENGTH * INBLOCK_FILEDATA_CNT) / (INDIRECT_POINTER_CNT * INBLOCK_FILEDATA_CNT);
            int dentry_offset = (inode->i_blocks_count - INLINE_INODE_NUM - FIRST_LEVEL_LENGTH * INBLOCK_FILEDATA_CNT) % (INDIRECT_POINTER_CNT * INBLOCK_FILEDATA_CNT);
            if (dentry_offset == 0) {
                int inode_num = _inode_map->get_free_inode();
                IndirectPointerBlock* nexindblock = new IndirectPointerBlock();
                _inode_cache->insert(inode_num, (INode*)nexindblock);
                inode->i_indirect_pointer_id[dentry_id] = inode_num;
            }
            IndirectPointerBlock* nexindblock = (IndirectPointerBlock*)getINode(inode->i_indirect_pointer_id[dentry_id]);
            int data_block_id = (int) (dentry_offset / INBLOCK_FILEDATA_CNT);
            int data_block_offset = dentry_offset % INBLOCK_FILEDATA_CNT;
            if (data_block_offset == 0) {
                int inode_num = _inode_map->get_free_inode();
                FileDataBlock* nexblock = new FileDataBlock();
                _inode_cache->insert(inode_num, (INode*)nexblock);
                nexindblock->data_block_ids[data_block_id] = inode_num;
            }
            FileDataBlock* nexblock = (FileDataBlock* )getINode(nexindblock->data_block_ids[data_block_id]);
            nexblock->file_data_blocks[data_block_offset] = *dentry;
            inode->i_blocks_count++;
            return true;
        } else {
            std::cout << "ERROR INODE: Insert file data out of maximum range." << std::endl;
            exit(1);
            return false;
        }
        return true;
    };


    void persistInode(INode* inode, unsigned int logid);
    bool updateBlockAddress(int ino, unsigned int block_id, PhyAddress addr) {
        // printf("DEBUG: Callback Write, Updating Block address %d, %d, %lu, %lu\n", ino, block_id, addr.logid, addr.offset);
        // for trace replay
        block_id = block_id % 131727616;
        INode* inode = getINode(ino);
        // printf("DEBUG: Callback Write, Updating Block address %d, %d, %lu, %lu\n", ino, block_id, addr.logid, addr.offset);
        if (block_id >= inode->i_blocks_count) {
            // printf("Init block id: %d, inode block count: %d\n", block_id, inode->i_blocks_count);
            // create inode for all the blocks from inode->i_blocks_count to block_id
            // for (int i = inode->i_blocks_count; i < block_id + 1; i++) {
            //     PhyAddress addr_tmp = {0, 0};
            //     if (i < INLINE_ADDR_NUM) {
            //         inode->i_blocks[i] = addr_tmp;
            //     } else if (i < INLINE_ADDR_NUM + FIRST_LEVEL_LENGTH * INBLOCK_DATA_POINTER_CNT) {
            //         int dentry_id = (i - INLINE_ADDR_NUM) / INBLOCK_DATA_POINTER_CNT;
            //         int dentry_offset = (i - INLINE_ADDR_NUM) % INBLOCK_DATA_POINTER_CNT;
            //         if (dentry_offset == 0) {
            //             int inode_num = _inode_map->get_free_inode();
            //             DataPointerBlock* nexblock = new DataPointerBlock();
            //             _inode_cache->insert(inode_num, (INode*)nexblock);
            //             inode->i_dentry_ids[dentry_id] = inode_num;
            //             // NexFS::persistInode(inode, TMP_META_LOG_ID);
            //         }
            //         DataPointerBlock* nexblock = (DataPointerBlock*)getINode(inode->i_dentry_ids[dentry_id]);
            //         nexblock->data_blocks[dentry_offset] = addr_tmp;
            //         // _inode_map->persist((INode*)nexblock, (unsigned int) inode->i_dentry_ids[dentry_id],  TMP_META_LOG_ID);
            //     } else if (i < INLINE_ADDR_NUM + FIRST_LEVEL_LENGTH * INBLOCK_DATA_POINTER_CNT + SECOND_LEVEL_LENGTH * INDIRECT_POINTER_CNT * INBLOCK_DATA_POINTER_CNT) {
            //         int dentry_id = (i - INLINE_ADDR_NUM - FIRST_LEVEL_LENGTH * INBLOCK_DATA_POINTER_CNT) / (INDIRECT_POINTER_CNT * INBLOCK_DATA_POINTER_CNT);
            //         int dentry_offset = (i - INLINE_ADDR_NUM - FIRST_LEVEL_LENGTH * INBLOCK_DATA_POINTER_CNT) % (INDIRECT_POINTER_CNT * INBLOCK_DATA_POINTER_CNT);
            //         if (dentry_offset == 0) {
            //             int inode_num1 = _inode_map->get_free_inode();
            //             IndirectPointerBlock* nexindblock = new IndirectPointerBlock();
            //             _inode_cache->insert(inode_num1, (INode*)nexindblock);
            //             inode->i_indirect_pointer_id[dentry_id] = inode_num1;
            //             // NexFS::persistInode(inode, TMP_META_LOG_ID);
            //         }
            //         IndirectPointerBlock* nexindblock = (IndirectPointerBlock*)getINode(inode->i_indirect_pointer_id[dentry_id]);
            //         int data_block_id = (int) (dentry_offset / INBLOCK_DATA_POINTER_CNT);
            //         int data_block_offset = dentry_offset % INBLOCK_DATA_POINTER_CNT;
            //         if (data_block_offset == 0) {
            //             int inode_num = _inode_map->get_free_inode();
            //             DataPointerBlock* nexblock = new DataPointerBlock();
            //             _inode_cache->insert(inode_num, (INode*)nexblock);
            //             nexindblock->data_block_ids[data_block_id] = inode_num;
            //             // _inode_map->persist((INode*)nexindblock, (unsigned int) inode->i_indirect_pointer_id[dentry_id], TMP_META_LOG_ID);
            //         }
            //         DataPointerBlock* nexblock = (DataPointerBlock*)getINode(nexindblock->data_block_ids[data_block_id]);
            //         nexblock->data_blocks[data_block_offset] = addr_tmp;
            //         // _inode_map->persist((INode*)nexblock,(unsigned int) nexindblock->data_block_ids[data_block_id], TMP_META_LOG_ID);
            //     } else {
            //         std::cout << "ERROR INODE: Allocate block id out of maximum range." << std::endl;
            //     }
            // }
            inode->i_blocks_count = block_id + 1;
        }
        if (inode->i_dentry_map.find(block_id) == inode->i_dentry_map.end()) {
            inode->i_dentry_map[block_id] = addr;
        } else {
            PhyAddress old_addr = inode->i_dentry_map[block_id];
            NexFS::markInvalid(old_addr.logid, old_addr.offset);
            inode->i_dentry_map[block_id] = addr;
        }
        // printf("allocate pba entries finished.\n");
        // update the block address, and make the old block address invalid.
        // if (block_id < INLINE_ADDR_NUM) {
        //     // use NexFS::markInvalid to mark the old block invalid
        //     PhyAddress old_addr = inode->i_blocks[block_id];
        //     if (old_addr.logid != 0 || old_addr.offset != 0) {
        //         // printf("Level 1\n");
        //         NexFS::markInvalid(old_addr.logid, old_addr.offset);
        //     }
        //     inode->i_blocks[block_id] = addr;
        // } else if (block_id < INLINE_ADDR_NUM + FIRST_LEVEL_LENGTH * INBLOCK_DATA_POINTER_CNT) {
        //     int dentry_id = (block_id - INLINE_ADDR_NUM) / INBLOCK_DATA_POINTER_CNT;
        //     int dentry_offset = (block_id - INLINE_ADDR_NUM) % INBLOCK_DATA_POINTER_CNT;
        //     int inode_num = inode->i_dentry_ids[dentry_id];
        //     DataPointerBlock* nexblock = (DataPointerBlock*)getINode(inode_num);
        //     PhyAddress old_addr = nexblock->data_blocks[dentry_offset];
        //     if (old_addr.logid != 0 || old_addr.offset != 0) {
        //         // printf("Level 2\n");
        //         NexFS::markInvalid(old_addr.logid, old_addr.offset);
        //     }
        //     nexblock->data_blocks[dentry_offset] = addr;
        // } else if (block_id < INLINE_ADDR_NUM + FIRST_LEVEL_LENGTH * INBLOCK_DATA_POINTER_CNT + SECOND_LEVEL_LENGTH * INDIRECT_POINTER_CNT * INBLOCK_DATA_POINTER_CNT) {
        //     int dentry_id = (block_id - INLINE_ADDR_NUM - FIRST_LEVEL_LENGTH * INBLOCK_DATA_POINTER_CNT) / (INDIRECT_POINTER_CNT * INBLOCK_DATA_POINTER_CNT);
        //     int dentry_offset = (block_id - INLINE_ADDR_NUM - FIRST_LEVEL_LENGTH * INBLOCK_DATA_POINTER_CNT) % (INDIRECT_POINTER_CNT * INBLOCK_DATA_POINTER_CNT);
        //     int inode_num = inode->i_indirect_pointer_id[dentry_id];
        //     IndirectPointerBlock* nexindblock = (IndirectPointerBlock*)getINode(inode_num);
        //     DataPointerBlock* nexblock = (DataPointerBlock*)getINode(nexindblock->data_block_ids[(int) (dentry_offset / INBLOCK_DATA_POINTER_CNT)]);
        //     PhyAddress old_addr = nexblock->data_blocks[dentry_offset % INBLOCK_DATA_POINTER_CNT];
        //     if (old_addr.logid != 0 || old_addr.offset != 0) {
        //         // printf("Level 3\n");
        //         NexFS::markInvalid(old_addr.logid, old_addr.offset);
        //     }
        //     nexblock->data_blocks[dentry_offset % INBLOCK_DATA_POINTER_CNT] = addr;
        // } else {
        //     std::cout << "ERROR INODE: in update Block id out of range." << std::endl;
        //     return false;
        // }
        // verify the block id is updated by printing it out
        // PhyAddress addr1 = getBlockAddress(ino, block_id);
        // // printf("DEBUG: Callback Write, Updated Block address %d, %d, %lu, %lu\n", ino, block_id, addr1.logid, addr1.offset);

        // if(block_id > 1){
        //     PhyAddress addr2 = getBlockAddress(ino, block_id-1);
        //     // printf("DEBUG: Callback Write, Updated Previous Block address %d, %d, %lu, %lu\n", ino, block_id-1, addr2.logid, addr2.offset);
        // }

        // printf("Callback Write Done\n");
        return true;
    };
}

// Add an element to the queue.
void SafePOSIXReqQueue::enqueue(NexFS::IORequest* req)
{
    std::unique_lock<std::mutex> lock(m);
    // print q size
    // // tprintf("ENQUEUE: Die %d, Chl %d, Queue Size: %d\n", this->die->die_id, this->die->chl_id, q.size());

    // check and block when the queue is full
    while(q.size() >= this->max_q_depth){
        // printf("DEBUG: wait for req queue\n");
        c_full.wait(lock);
    }
    // insert req into the queue to make sure the requests from the same block follow the order of their page id
    if(req->rw == 0){
        auto it = q.begin();
        while (it != q.end() && ((*it)->rw == 0 && ((*it)->batch_page_size + (*it)->batch_id <= req->batch_page_size + req->batch_id))) {
            ++it;
        }
        q.insert(it, req);
    }
    else{
        q.push_back(req);
    }
    c_empty.notify_one();
}

// Add an element to the queue.
void SafeSSDReqQueue::enqueue(NexFS::IORequest* req)
{
    std::unique_lock<std::mutex> lock(m);
    // print q size
    // // tprintf("ENQUEUE: Die %d, Chl %d, Queue Size: %d\n", this->die->die_id, this->die->chl_id, q.size());

    // check and block when the queue is full
    while(q.size() >= this->max_q_depth){
        // printf("DEBUG: wait for req queue\n");
        c_full.wait(lock);
    }
    // insert req into the queue to make sure the requests from the same block follow the order of their page id
    // if(req->rw == 0){
    //     auto it = q.begin();
    //     while (it != q.end() && ((*it)->rw == 0)) {
    //         ++it;
    //     }
    //     q.insert(it, req);
    // }
    // else{
    q.push_back(req);
    // }
    c_empty.notify_one();
}

// Add an element to the queue.
void SafeLimitedQueue::enqueue(Request* req)
{
    std::unique_lock<std::mutex> lock(m);
    // print q size
    // // tprintf("ENQUEUE: Die %d, Chl %d, Queue Size: %d\n", this->die->die_id, this->die->chl_id, q.size());

    // check and block when the queue is full
    while(q.size() >= this->max_q_depth){
        // printf("DEBUG: wait for req queue\n");
        c_full.wait(lock);
    }
    // insert req into the queue to make sure the requests from the same block follow the order of their page id
    // if(req->rw == 0){
    //     auto it = q.begin();
    //     while (it != q.end() && ((*it)->rw == 0)) {
    //         ++it;
    //     }
    //     q.insert(it, req);
    // }
    // else{
    q.push_back(req);
    // }
    c_empty.notify_one();
}


// Add an element to the queue.
// GC write requests go to separate low-priority queue with limiting.
void SafePOSIXReqWQueue::enqueue(NexFS::IORequest* req)
{
    std::unique_lock<std::mutex> lock(m);
    // print q size
    // // tprintf("ENQUEUE: Die %d, Chl %d, Queue Size: %d\n", this->die->die_id, this->die->chl_id, q.size());
    if (req->rw == 1) {
        // Handle GC write requests separately (lower priority queue)
        if (req->is_gc_write) {
            // Block if GC queue is full
            while(q_gc_w.size() >= this->max_gc_wq_depth){
                // printf("DEBUG: GC write queue full, waiting...\n");
                c_gc_full.wait(lock);
            }
            q_gc_w.push_back(req);
            c_empty_write.notify_one();
            c_empty.notify_one();
            return;
        }
        // printf("DEBUG: Write Queue Size: %d\n", q_w.size());
        while(q_w.size() >= this->max_wq_depth){
            // printf("DEBUG: wait for req queue\n");
            c_full.wait(lock);
        }
        q_w.push_back(req);
        c_empty_write.notify_one();
    } else {
        // printf("DEBUG: Read Queue Size: %d\n", q_r.size());
        while(q_r.size() >= this->max_rq_depth){
            // printf("DEBUG: wait for req queue\n");
            c_full.wait(lock);
        }
        auto it = q_r.begin();
        while (it != q_r.end() && ((*it)->batch_page_size + (*it)->batch_id <= req->batch_page_size + req->batch_id)) {
            ++it;
        }
        // q_r.push_back(req);
        q_r.insert(it, req);
        counter++;
        c_empty_read.notify_one();
    }
    c_empty.notify_one();
}

// Get the "front"-element.
// If the queue is empty, wait till a element is avaiable.
NexFS::IORequest* SafePOSIXReqQueue::dequeue(void)
{
    std::unique_lock<std::mutex> lock(m);
    while(q.empty())
    {
    // release lock as long as the wait and reaquire it afterwards.
        // printf("DEBUG: wait for req queue\n");
        c_empty.wait(lock);
    }
    // Request* val = q.front();
    // pop the first element from this->q;
    NexFS::IORequest* val = q.front();
    val->io_queue_size = q.size();
    q.pop_front();

    // notify the waiting threads
    c_full.notify_all();

    return val;
}

// Get the "front"-element.
// If the queue is empty, wait till a element is avaiable.
NexFS::IORequest* SafeSSDReqQueue::dequeue(void)
{
    std::unique_lock<std::mutex> lock(m);
    while(q.empty())
    {
    // release lock as long as the wait and reaquire it afterwards.
        // printf("DEBUG: wait for req queue\n");
        c_empty.wait(lock);
    }
    // Request* val = q.front();
    // pop the first element from this->q;
    NexFS::IORequest* val = q.front();
    q.pop_front();

    // notify the waiting threads
    c_full.notify_all();

    return val;
}

// Get the "front"-element.
// If the queue is empty, wait till a element is avaiable.
Request* SafeLimitedQueue::dequeue(void)
{
    std::unique_lock<std::mutex> lock(m);
    while(q.empty())
    {
    // release lock as long as the wait and reaquire it afterwards.
        // printf("DEBUG: wait for req queue\n");
        c_empty.wait(lock);
    }
    // Request* val = q.front();
    // pop the first element from this->q;
    Request* val = q.front();
    q.pop_front();

    // notify the waiting threads
    c_full.notify_all();

    return val;
}

// Get the "front"-element.
// If the queue is empty, wait till a element is avaiable.
NexFS::IORequest* SafePOSIXReqWQueue::dequeue(void)
{
    std::unique_lock<std::mutex> lock(m);
    while(q_r.empty() && q_w.empty())
    {
    // release lock as long as the wait and reaquire it afterwards.
        // printf("DEBUG: wait for req queue\n");
        c_empty.wait(lock);
    }
    // Request* val = q.front();
    // pop the first element from this->q;
    // a random integer number
    int cnt = rand() % 2;
    if(cnt != 0) {
        if(!q_r.empty()) {
            NexFS::IORequest* val = q_r.front();
            val->posix_queue_size = q_r.size() + q_w.size();
            q_r.pop_front();
            c_full.notify_all();
            return val;
        } else {
            NexFS::IORequest* val = q_w.front();
            val->posix_queue_size = q_r.size() + q_w.size();
            q_w.pop_front();
            c_full.notify_all();
            return val;
        }
    } else {
        if(!q_w.empty()) {
            NexFS::IORequest* val = q_w.front();
            val->posix_queue_size = q_r.size() + q_w.size();
            q_w.pop_front();
            c_full.notify_all();
            return val;
        } else {
            NexFS::IORequest* val = q_r.front();
            val->posix_queue_size = q_r.size() + q_w.size();
            q_r.pop_front();
            c_full.notify_all();
            return val;
        }
    }
    // counter = (counter + 1) % 5000;

}

// Get a read request from the read queue only.
// If the read queue is empty, wait till a read request is available.
NexFS::IORequest* SafePOSIXReqWQueue::dequeue_read(void)
{
    std::unique_lock<std::mutex> lock(m);
    while(q_r.empty())
    {
        c_empty_read.wait(lock);
    }
    NexFS::IORequest* val = q_r.front();
    val->posix_queue_size = q_r.size() + q_w.size();
    q_r.erase(q_r.begin());
    c_full.notify_all();
    return val;
}

// Get a write request from the write queue only.
// Uses time-slice scheduling: regular writes get 3/4 share, GC writes get 1/4 share.
// This prevents GC starvation while prioritizing application writes.
NexFS::IORequest* SafePOSIXReqWQueue::dequeue_write(void)
{
    std::unique_lock<std::mutex> lock(m);
    // Wait until either regular writes or GC writes are available
    while(q_w.empty() && q_gc_w.empty())
    {
        c_empty_write.wait(lock);
    }

    // Refresh time slices every 4 seconds (similar to SafeReqQueue)
    unsigned long long current_time = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    if (current_time - prev_refresh_us > 4000000) {
        regular_write_timeslice = 0;
        gc_write_timeslice = 0;
        prev_refresh_us = current_time;
    }

    NexFS::IORequest* val = nullptr;

    // Time-slice based fair scheduling (lower cost = more service = higher priority):
    // Regular writes: cost = 894 us (higher priority)
    // GC writes: cost = 894 * 2 = 1788 us (lower priority, ~1/3 service share)
    // This gives regular writes ~2/3 and GC writes ~1/3 of the bandwidth

    // If only one queue has items, serve from that queue
    if (q_w.empty() && !q_gc_w.empty()) {
        // Only GC writes available
        val = q_gc_w.front();
        val->posix_queue_size = q_r.size() + q_w.size() + q_gc_w.size();
        q_gc_w.pop_front();
        gc_write_timeslice += 1788;  // Higher cost for GC (2x = lower priority)
        c_gc_full.notify_one();
        return val;
    }
    if (!q_w.empty() && q_gc_w.empty()) {
        // Only regular writes available
        val = q_w.front();
        val->posix_queue_size = q_r.size() + q_w.size() + q_gc_w.size();
        q_w.erase(q_w.begin());
        regular_write_timeslice += 894;  // Lower cost for regular (higher priority)
        c_full.notify_all();
        return val;
    }

    // Both queues have items - use time-slice scheduling
    // Serve the queue with smaller accumulated time-slice (fair share)
    if (regular_write_timeslice <= gc_write_timeslice) {
        // Regular writes have had less service, serve regular
        val = q_w.front();
        val->posix_queue_size = q_r.size() + q_w.size() + q_gc_w.size();
        q_w.erase(q_w.begin());
        regular_write_timeslice += 894;
        c_full.notify_all();
    } else {
        // GC writes have had less service, serve GC
        val = q_gc_w.front();
        val->posix_queue_size = q_r.size() + q_w.size() + q_gc_w.size();
        q_gc_w.pop_front();
        gc_write_timeslice += 1788;  // Higher cost = gets fewer requests served
        c_gc_full.notify_one();
    }

    return val;
}

namespace NexFS {
    // TODO move this to page cache
    // SafePOSIXReqQueue posix_queue;
    SafePOSIXReqQueue io_queue;
    SafePOSIXReqQueue io_queue_blocked(65536);
    // SafeQueue<IORequest*> io_queue;
    // SafeQueue<IORequest*> posix_queue;
    SafePOSIXReqWQueue posix_queue;
    // CTSL::HashMap<VirtAddress, IORequest*> io_completion_queue;
    CTSL::HashMap<long long, IORequest*> io_completion_queue{1889};
    CTSL::HashMap<int, std::vector<IORequest*>*> io_request_map{1889};
    // std::shared_timed_mutex io_request_map_lock;
    // std::unordered_map<PhyAddress, std::vector<IORequest*>*> io_request_map;
    
    
    // add per log lock make it multiple thread 
    // add circular buffer for write
    #define CIRC_BUFFER_SIZE STORAGE_PAGE_SIZE * 64
    std::unordered_map<int, std::shared_timed_mutex*> log_locks;
    std::unordered_map<int, char*> write_circ_buffers;
    std::unordered_map<int, int> wps;
    std::unordered_map<int, std::vector<IORequest*>> buffered_io_requests;
    auto base_start = std::chrono::high_resolution_clock::now();

    // std::unordered_set<PhyAddress> on_the_fly_phyaddrs;
    // std::shared_timed_mutex on_the_fly_phyaddrs_lock;
    int io_unsuccess_count = 0;
    int io_unsuccess_count1 = 0;
    int read_success_count = 0;
    // SafeQueue<IORequest*> read_completion_queue;
    // SafeQueue<IORequest*> write_completion_queue;
    SafeSSDReqQueue read_completion_queue;
    SafeSSDReqQueue write_completion_queue;
    
    std::unordered_map<int, int> loop_cnt;
    // std::shared_timed_mutex bg_requests_lock;
    std::vector<IORequest*> background_requests;

    std::shared_timed_mutex stop_lock;
    bool stop_flag = false;

    std::shared_timed_mutex cq_lock;

    void background_iosubmit_thread() {
        // printf("Thread Launched for BG IO.\n");
        while (true) {
            IORequest* req = io_queue.dequeue();
            if (req->rw == 1) {
                assert(req->size == FS_PAGE_SIZE || req->size == STORAGE_PAGE_SIZE);
                if (req->size == STORAGE_PAGE_SIZE) {
                    req->issue_posix();
                    req->issue_cache();
                    req->issue_io();
                    req->issue_ssd();
                    
                    req->batch_page_size = 1;
                    int uid = NexFS::get_global_req_id();
                    int offset = NexFS::appendtoLog(req->logid, req->buffer, STORAGE_PAGE_SIZE, uid);
                    // **** DEBUGGING ****
                    // print the logid and offset
                    // printf("DEBUG: Write Request for logid %d, offset %d\n", req->logid, offset);
                    // if (offset == -1) {
                    //     // printf("Write Failed for logid %d\n", req->logid);
                    //     // the request should go back to cache
                    //     req->success = false;
                    //     req->complete_io();
                    //     req->complete_posix();
                    //     req->callback(req, offset);
                    //     continue;
                    // }
                    if (offset == -1) {
                        io_queue_blocked.enqueue(req);
                        // printf("IO_PATH: Read request failed for logid %d, offset %d\n", req->logid,req->offset);
                        continue;
                    }
                    // Set channel and die IDs for this write request
                    auto [chl, die] = NexFS::getChannelDieForLogOffset(req->logid, offset);
                    req->chl_id = chl;
                    req->chip_id = die;

                    cq_lock.lock();
                    background_requests.push_back(req);
                    cq_lock.unlock();
                    PhyAddress logid = {req->logid, (unsigned int)offset};
                    NexFS::updateReverseMapping(req->logid, logid, req->va);
                    std::vector<IORequest*>* reqs = new std::vector<IORequest*>();
                    reqs->push_back(req);
                    // WHY make sure there is only one write request for the same logid, why?
                    // io_request_map_lock.lock();
                    // assert(io_request_map.find(logid) == io_request_map.end());
                    // io_request_map[uid] = reqs;
                    // printf("DEBUG: io map insert uid %d, logid %d, offset %d\n", uid, req->logid, offset);
                    io_request_map.insert(uid, reqs);
                    // io_request_map_lock.unlock();
                    continue;
                } else {
                    printf("Write Failed for logid %d, granularity mismatch\n", req->logid);
                    exit(1);
                }
            } else if (req->rw == 0) {
                // read from the disk
                assert(req->size == STORAGE_PAGE_SIZE);
                PhyAddress logid = {req->logid, req->offset};
                // printf("IO_PATH: Read request dequeued from io queue logid %d, offset %d\n", req->logid, req->offset);
                req->issue_ssd();
                // Set channel and die IDs for this read request (before going to SSD)
                auto [chl, die] = NexFS::getChannelDieForLogOffset(req->logid, req->offset);
                req->chl_id = chl;
                req->chip_id = die;

                // TODO we should remove this if necessary, the only purpose is to retreive the requests
                int uid = NexFS::get_global_req_id();
                bool success = NexFS::readfromLog(req->logid, req->buffer, req->size, req->offset, uid, false);
                // of course we can optimize this later
                if (!success) {
                    req->was_throttled = true;  // Mark as throttled (congestion control or GC blocked)
                    io_queue_blocked.enqueue(req);
                    // printf("IO_PATH: Read request failed for logid %d, offset %d\n", req->logid,req->offset);
                    continue;
                }
                // printf("DEBUG: io map before insert 2 uid %d, logid %d, offset %d\n", uid, req->logid, req->offset);
                // io_request_map_lock.lock();
                // assert(io_request_map.find(logid) == io_request_map.end());
                logid = {req->logid, req->offset};
                std::vector<IORequest*>* reqs = new std::vector<IORequest*>();
                reqs->push_back(req);
                // io_request_map[uid] = reqs;
                // printf("DEBUG: io map insert uid %d, logid %d, offset %d\n", uid, req->logid, req->offset);
                io_request_map.insert(uid, reqs);
                // io_request_map_lock.unlock();
                // }
                cq_lock.lock();
                background_requests.push_back(req);
                cq_lock.unlock();
                read_success_count++;
                // on_the_fly_phyaddrs.insert(logid);
                // on_the_fly_phyaddrs_lock.unlock();
                // io_request_map_lock.unlock();
            }
        }
    };

    
    void background_iosubmit_forblocked_thread() {
        // printf("Thread Launched for BG IO.\n");
        while (true) {
            IORequest* req = io_queue_blocked.dequeue();
            if (req->rw == 1) {
                assert(req->size == FS_PAGE_SIZE || req->size == STORAGE_PAGE_SIZE);
                if (req->size == STORAGE_PAGE_SIZE) {
                    req->issue_ssd();
                    req->issue_cache();
                    req->issue_io();
                    req->batch_page_size = 1;
                    int uid = NexFS::get_global_req_id();
                    int offset = NexFS::appendtoLog(req->logid, req->buffer, STORAGE_PAGE_SIZE, uid);
                    // **** DEBUGGING ****
                    // print the logid and offset
                    // printf("DEBUG: Write Request for logid %d, offset %d\n", req->logid, offset);
                    if (offset == -1) {
                        // printf("Write Failed for logid %d\n", req->logid);
                        // the request should go back to cache
                        req->success = false;
                        req->callback(req, offset);
                        continue;
                    }
                    // Set channel and die IDs for this write request
                    auto [chl, die] = NexFS::getChannelDieForLogOffset(req->logid, offset);
                    req->chl_id = chl;
                    req->chip_id = die;

                    cq_lock.lock();
                    background_requests.push_back(req);
                    cq_lock.unlock();
                    PhyAddress logid = {req->logid, (unsigned int)offset};
                    NexFS::updateReverseMapping(req->logid, logid, req->va);
                    std::vector<IORequest*>* reqs = new std::vector<IORequest*>();
                    reqs->push_back(req);
                    // WHY make sure there is only one write request for the same logid, why?
                    // io_request_map_lock.lock();
                    // assert(io_request_map.find(logid) == io_request_map.end());
                    // io_request_map[uid] = reqs;
                    // printf("DEBUG: io map insert uid %d, logid %d, offset %d\n", uid, req->logid, req->offset);
                    io_request_map.insert(uid, reqs);
                    // io_request_map_lock.unlock();
                    continue;
                } else {
                    printf("Write Failed for logid %d, granularity mismatch\n", req->logid);
                    exit(1);
                }
            } else if (req->rw == 0) {
                // read from the disk
                assert(req->size == STORAGE_PAGE_SIZE);
                PhyAddress logid = {req->logid, req->offset};
                // printf("IO_PATH: Read request dequeued from io queue logid %d, offset %d\n", req->logid, req->offset);
                req->issue_ssd();
                // Set channel and die IDs for this read request (before going to SSD)
                auto [chl, die] = NexFS::getChannelDieForLogOffset(req->logid, req->offset);
                req->chl_id = chl;
                req->chip_id = die;

                // TODO we should remove this if necessary, the only purpose is to retreive the requests
                // io_request_map_lock.lock();
                // if (io_request_map.find(logid) != io_request_map.end()) {
                //     io_request_map_lock.unlock();
                //     io_queue_blocked.enqueue(req);
                //     continue;
                // } else {

                int uid = NexFS::get_global_req_id();
                bool success = NexFS::readfromLog(req->logid, req->buffer, req->size, req->offset, uid, false);
                // TODO, if not success, block the request here until the GC is finished.
                if (!success) {
                    req->was_throttled = true;  // Mark as throttled (congestion control or GC blocked)
                    // io_request_map_lock.unlock();
                    if (NexFS::checkLogGC(req->logid)) {
                        // printf("IO_PATH: Read request failed for logid %d, offset %d\n",req->logid, req->offset);
                        if(NexFS::stop_flag) {
                            // request->success = false;
                            io_completion_queue.insert(req->id, req);
                            // request->callback(request, -1);
                            continue;
                        }
                        if (req->regenerated == true) {
                            // Already regenerated - treat as cache hit and complete immediately
                            // The data was already copied during GC, so no need to read from log
                            io_completion_queue.insert(req->id, req);
                            read_success_count++;
                            continue;
                        }
                        req->regenerated = true;
                        posix_queue.enqueue(req);
                    } else {
                        io_queue_blocked.enqueue(req);
                    }

                    // printf("IO_PATH: Read request failed for logid %d, offset %d\n", req->logid,req->offset);
                    continue;
                }
                logid = {req->logid, req->offset};
                std::vector<IORequest*>* reqs = new std::vector<IORequest*>();
                reqs->push_back(req);
                // io_request_map[uid] = reqs;
                // printf("DEBUG: io map insert uid %d, logid %d, offset %d\n", uid, req->logid, req->offset);
                io_request_map.insert(uid, reqs);
                // io_request_map_lock.unlock();
                // }
                cq_lock.lock();
                background_requests.push_back(req);
                cq_lock.unlock();
                read_success_count++;
                // on_the_fly_phyaddrs.insert(logid);
                // on_the_fly_phyaddrs_lock.unlock();
                // io_request_map_lock.unlock();
            }
        }
    };

    
    // void background_iocollect_thread() {
    //     // printf("Thread Launched for BG IO.\n");
    //     while (true) {
    //         Request* req = _ssd->get_completion();
            // int logID = req->zone_id;
            // NexFS::updateLogProfile(logID, req->size, req->time_request_completed - req->time_request_issued, req->write_ptr, req->op);
    //         if (req->op == 0) {
    //             // printf("Request pushed to read completion queue.\n");
    //             read_completion_queue.enqueue((IORequest*)req);
    //         } else {
    //             write_completion_queue.enqueue((IORequest*)req);
    //         }
    //     }
    // };

    void background_iocomplete_read_thread() {
        // printf("Thread Launched for BG IO.\n");
        while (true) {
            // Request* req = (Request*) (read_completion_queue.dequeue());
            Request* req = _ssd->get_read_completion();
            // printf("DEBUG: Read Completion for logid %d, offset %d, uid %d\n", req->zone_id, req->write_ptr, req->uid);
            int logID = req->zone_id;
            NexFS::updateLogProfile(logID, req->size, req->time_request_completed - req->time_request_issued, req->write_ptr, req->op);
            NexFS::updateReadCompleteLog(logID, req->time_request_completed - req->time_request_issued);
            NexFS::reqCompleteLog(logID);
            PhyAddress logid = {(unsigned long)req->zone_id, (unsigned long)req->write_ptr};
            std::vector<IORequest*>* reqs = nullptr;
            // printf("IO_PATH: Read request completed for logid %d, offset %d\n", req->zone_id, req->write_ptr);
            // io_request_map_lock.lock();
            // if (io_request_map.find(logid) != io_request_map.end()) {
            //     reqs = io_request_map[logid];
            //     io_request_map.erase(logid);
            // } else {
            //     printf("ERROR: some read requests's origional posix request is lost.");
            //     io_request_map_lock.unlock();
            //     exit(1);
            // }
            // io_request_map_lock.unlock();
            // assert(io_request_map.find(req->uid, reqs));
            // if (io_request_map.find(req->uid, reqs) == false) {
            //     // io_request_map_lock.unlock();
            //     // printf("ERROR: some read requests's origional posix request is lost.");
            //     printf("ASSERTION::::: Request not found in io_request_map, uid %d, logid %d, offset %d\n", req->uid, req->zone_id, req->write_ptr);
            //     while(1) {}
            //     exit(1);
            //     continue;
            // }
            io_request_map.pop(req->uid, reqs);
            // printf("DEBUG: io map found uid %d, logid %d, offset %d\n", req->uid, req->zone_id, req->write_ptr);
            // reqs = io_request_map[req->uid];
            if (reqs == nullptr) {
                continue;
            }
            for (auto req : *reqs) {
                req->complete_io();
                req->complete_posix();
                // printf("IO_PATH: Read request inserted to io completion queue for request id %d\n", req->id);
                io_completion_queue.insert(req->id, req);
                req->callback(req, logid.offset);
            }
            delete reqs;
        }
    };

    void background_iocomplete_write_thread() {
        // printf("Thread Launched for BG IO.\n");
        while (true) {
            // Request* req1 = (Request*) (write_completion_queue.dequeue());
            Request* req1 = _ssd->get_write_completion();
            PhyAddress logid = {(unsigned long)req1->zone_id, (unsigned long)req1->write_ptr};
            int logID = req1->zone_id;
            NexFS::updateLogProfile(logID, req1->size, req1->time_request_completed - req1->time_request_issued, req1->write_ptr, req1->op);
            NexFS::reqCompleteLog((int) (req1->zone_id));
            // Canonical eZNS: decrement per-zone write queue depth in lockstep.
            NexFS::writeReqCompleteLog((int) (req1->zone_id));
            std::vector<IORequest*>* reqs = nullptr;
            // io_request_map_lock.lock();
            // if (io_request_map.find(logid) != io_request_map.end()) {
            //     reqs = io_request_map[logid];
            //     io_request_map.erase(logid);
            // }
            // io_request_map_lock.unlock();
            // assert(io_request_map.find(req1->uid, reqs));
            io_request_map.pop(req1->uid, reqs);
            // printf("DEBUG: io map found uid %d, logid %d, offset %d\n", req1->uid, req1->zone_id, req1->write_ptr);
            // reqs = io_request_map[req1->uid];
            if (reqs == nullptr) {
                continue;
            }
            for (auto req : *reqs) {
                req->callback(req, logid.offset);
                req->complete_io();
                req->complete_posix();
            }
            delete reqs;
        }
    };

    void background_iocomplete_read_replaybio_thread() {
        // printf("Thread Launched for BG IO.\n");
        while (true) {
            // Request* req = (Request*) (read_completion_queue.dequeue());
            Request* req = _ssd->get_read_completion();
            // printf("DEBUG: Read Completion for logid %d, offset %d, uid %d\n", req->zone_id, req->write_ptr, req->uid);
            int logID = req->zone_id;
            NexFS::updateLogProfile(logID, req->size, req->time_request_completed - req->time_request_issued, req->write_ptr, req->op);
            NexFS::updateReadCompleteLog(logID, req->time_request_completed - req->time_request_issued);
            NexFS::reqCompleteLog(logID);
            PhyAddress logid = {(unsigned long)req->zone_id, (unsigned long)req->write_ptr};
            std::vector<IORequest*>* reqs = nullptr;
            io_request_map.pop(req->uid, reqs);
            if (reqs == nullptr) {
                continue;
            }
            for (auto req : *reqs) {
                req->complete_io();
                req->complete_posix();
                io_completion_queue.insert(req->id, req);
                // req->callback(req, logid.offset);
            }
            delete reqs;
        }
    };

    void background_iocomplete_write_replaybio_thread() {
        // printf("Thread Launched for BG IO.\n");
        while (true) {
            // Request* req1 = (Request*) (write_completion_queue.dequeue());
            Request* req1 = _ssd->get_write_completion();
            PhyAddress logid = {(unsigned long)req1->zone_id, (unsigned long)req1->write_ptr};
            int logID = req1->zone_id;
            NexFS::updateLogProfile(logID, req1->size, req1->time_request_completed - req1->time_request_issued, req1->write_ptr, req1->op);
            NexFS::reqCompleteLog((int) (req1->zone_id));
            // Canonical eZNS: decrement per-zone write queue depth in lockstep.
            NexFS::writeReqCompleteLog((int) (req1->zone_id));
            std::vector<IORequest*>* reqs = nullptr;
            io_request_map.pop(req1->uid, reqs);
            if (reqs == nullptr) {
                continue;
            }
            for (auto req : *reqs) {
                // req->callback(req, logid.offset);
                req->complete_io();
                req->complete_posix();
                io_completion_queue.insert(req->id, req);
                req->callback(req, logid.offset);
            }
            delete reqs;
        }
    };


    std::vector<int> get_all_queue_sizes() {
        std::vector<int> sizes;
        sizes.push_back(io_queue.size());
        sizes.push_back(posix_queue.size());
        sizes.push_back(read_completion_queue.size());
        sizes.push_back(write_completion_queue.size());
        sizes.push_back(_ssd->get_completion_read_size());
        sizes.push_back(_ssd->get_completion_write_size());
        // get _ssd queue size
        std::vector<int> ssd_sizes = _ssd->get_die_queue_size();
        sizes.insert(sizes.end(), ssd_sizes.begin(), ssd_sizes.end());
        // sizes.push_back(_ssd->get_queue_size());
        return sizes;
    };

}

#endif