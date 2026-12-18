#ifndef PAGECACHE_H
#define PAGECACHE_H

#include <mutex>
#include <include/log.hpp>
#include <include/dentry.hpp>
#include <include/inode.hpp>
#include <include/zonepool.hpp>
#include <include/allocationscheme.hpp>
#include <include/file_io_stats.hpp>
#include <string>
#include <iostream>
#include <condition_variable>
#include <chrono>

#define FLUSH_PAGE_BATCH_SIZE 128

#define CACHE_ERROR_MSG "PageCache Error: "
#define CACHE_PRINT_ERROR(msg) std::cerr << CACHE_ERROR_MSG << msg << std::endl;

#include <atomic>
#include <shared_mutex>

// using namespace NexFS;

namespace NexFS {
    // Global file I/O statistics map for perfect_prediction baseline
    std::unordered_map<int, FileIOStatistics*> file_io_stats;
    std::shared_timed_mutex file_io_stats_lock;

    std::shared_timed_mutex unlinked_fds_lock;
    std::unordered_set<int> unlinked_fds;

    bool isinUnlinked(int fd) {
        std::shared_lock<std::shared_timed_mutex> lock(unlinked_fds_lock);
        return unlinked_fds.find(fd) != unlinked_fds.end();
    };
    void updateMapping(VirtAddress va, PhyAddress lba);
    // 4KB Page Node
    class PageNode {
    public:
        PageNode* next;
        PageNode* prev;
        off_t cache_offset;
        VirtAddress va;
        int assigned_logid;
        bool dirty;
        bool is_gc_dirty;  // True if this page was dirtied by GC
        std::atomic<int> access_count;
        std::shared_timed_mutex nodeMutex;
        PageNode(off_t offset) {
            cache_offset = offset;
            next = nullptr;
            prev = nullptr;
            dirty = false;
            is_gc_dirty = false;
            access_count.store(0, std::memory_order_relaxed);
        }
        PageNode() {
            next = nullptr;
            prev = nullptr;
            dirty = false;
            is_gc_dirty = false;
            access_count.store(0, std::memory_order_relaxed);
        };
    };

    class LRUPageCache {
    public:
        LRUPageCache();
        LRUPageCache(off_t size, std::string allocScheme);
        ~LRUPageCache();
        bool readPage(VirtAddress va, char* buffer);
        void writePage(VirtAddress va, char* buffer, bool is_gc = false);
        void drop();
        // linked list to implement LRU
        PageNode* clean_head;
        PageNode* clean_tail;
        PageNode* dirty_head;
        PageNode* dirty_tail;
        std::atomic<int> dirty_pages_num;
        std::atomic<int> clean_pages_num;
        std::atomic<int> reclaimed_pages_num;
        // lock to protect linked list heads
        std::atomic<int> read_cache_hit;
        std::atomic<int> read_cache_miss;
        // std::mutex cleanLock;
        std::shared_timed_mutex cleanLock;
        // std::mutex cleanTailLock;
        std::mutex dirtyLock;
        // std::mutex dirtyTailLock;
        std::mutex freePageLock;
        // add a conditional variable on the free page lock
        std::condition_variable_any freePageCV;
        bool cache_ready = true;
        // hashmap for fast lookup
        CTSL::HashMap<VirtAddress, PageNode*> pageMap;
        // allocate memory for cache
        off_t cacheSize;
        void sync();
        std::thread bgflushthread;
        // handle returned write request
        double getCacheHitRatio() {
            int readhit = read_cache_hit.load();
            int readmiss = read_cache_miss.load();
            if (readhit + readmiss == 0) {
                return 0;
            } else {
                return ((double) readhit) / (readhit + readmiss);
            }
        }
        void handleWriteReturn(IORequest* req);
        void addPage(VirtAddress va, char* buffer, bool dirty, bool is_gc = false);
        bool pageExist(VirtAddress va);
        off_t getCacheUsed();
        std::vector<int> get_clean_dirty_pages();
        char* _cache;
        // NexFS::Log* _log;
        // lock to protect cacheUsed
        std::atomic<off_t> cacheUsed;
        std::atomic<off_t> cacheLastOffset;
        std::vector<off_t> freePages;
        AllocationScheme* _allocScheme;
        off_t LOW_WATERMARK;
        off_t HIGH_WATERMARK;
    private:

        enum WriteCallbackType {
            FORCED_EVICT,
            BG_FLUSH
        };
        // std::shared_timed_mutex writeCallbackLock;
        // std::vector<IORequest*> ontheflyWriteRequests;
        // a queue to handle the callback from write requests
        CTSL::HashMap<IORequest*, WriteCallbackType> writeCallbackMap{1889};
        CTSL::HashMap<IORequest*, int> writeCntCallbackMap{1889};
        std::vector<std::atomic<int>> ontheflySyncWrites;
        
        bool evictCleanPageBlock();
        bool evictCleanPageNonBlock();
        // void evictPage(PageNode* node);
        void evictPageAsync(PageNode* node, WriteCallbackType type);
        void removePage(PageNode* node);
        void insertPage(PageNode* node, bool dirty);
        
        void backgroundFlushThread();        
        
        // this function need to be thread-safe
        off_t getFreePage();
        void addFreePage(off_t page);
    };
    void updateMapping(VirtAddress va, PhyAddress lba);

    void IOCallbackWrite(IORequest* req, unsigned int offset) {
        req->complete_io();
        req->complete_posix();
        if(req->success) {
            _inode_map->lock(req->va.inode);
            NexFS::updateMapping(req->va, {req->logid, offset});
            // updateBlockAddress(req->va.inode, req->va.offset, {(unsigned int)(req->logid), offset});
            _inode_map->unlock(req->va.inode);
        }
        _cache->handleWriteReturn(req);
    };

    void IOCallbackWriteUpdOnly(IORequest* req, unsigned int offset) {
        req->complete_io();
        req->complete_posix();
        if(req->success) {
            _inode_map->lock(req->va.inode);
            // printf("IOCallbackWriteUpdOnly: %d %d %d %d\n", req->va.inode, req->va.offset, req->logid, offset);
            NexFS::updateMapping(req->va, {req->logid, offset});
            // updateBlockAddress(req->va.inode, req->va.offset, {(unsigned int)(req->logid), offset});
            _inode_map->unlock(req->va.inode);
        } else {
            // printf("FAILED!!!! IOCallbackWriteUpdOnly: %d %d %d %d\n", req->va.inode, req->va.offset, req->logid, offset);
            // exit(1);
        }
    };

    void IOCallbackRead(IORequest* req, unsigned int offset) {
        // long long t1 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
        
        _cache->addPage(req->va, req->buffer, false);
        
        // long long t2 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
        // printf("Cache:Call back read add page. Time: %lld\n", t2 - t1);
        // clean_pages_num.fetch_add(1);
        return;
    };
    


    void InodeCallbackWrite(IORequest* req, unsigned int offset) {
        _inode_map->insert(req->va.inode, {(unsigned int)(req->logid), offset});
    };

    void InodeCallbackRead(IORequest* req, unsigned int offset) {
        return;
    };

    void submit_posix_request(IORequest* req) {
        // printf("IO_PATH: Request submitted to POSIX SQ. Size: %d, RW: %d, Logid: %d, Offset: %d, VA: %lu %lu, buffer %d\n", req->size, req->rw, req->logid, req->offset, req->va.inode, req->va.offset, req->buffer);
        posix_queue.enqueue(req);
    }

    void submit_posix_read_request(IORequest* req) {
        // Submits a read request to the posix queue
        posix_queue.enqueue(req);
    }

    void submit_posix_write_request(IORequest* req) {
        // Submits a write request to the posix queue
        posix_queue.enqueue(req);
    }

    void submit_io_request(IORequest* req) {
        // printf("Request submitted to IO SQ. Size: %d, RW: %d, Logid: %d, Offset: %d, VA: %lu %lu, buffer %d\n", req->size, req->rw, req->logid, req->offset, req->va.inode, req->va.offset, req->buffer);
        io_queue.enqueue(req);
    };

    void wait_for_io_completion(long long reqid) {
        IORequest* req = nullptr;
        io_completion_queue.pop(reqid, req);
        // tprintf("Request completed at User Level, Size: %d, RW: %d, Logid: %d, Offset: %d, VA: %lu %lu, buffer %d\n", req->size, req->rw, req->logid, req->offset, req->va.inode, req->va.offset, req->buffer);
        return;
    };

    // (char* buffer, int size, int rw, int logid, int offset, VirtAddress va, IOCallback callback) 
    void INodeMap::persist(INode* inode, unsigned int inode_id, unsigned int logid) {
        // std::cout << "Buffer Size: " << FS_PAGE_SIZE << "; " << "Size of Inode:" << sizeof(INode) << std::endl;
        char* buffer = new char[FS_PAGE_SIZE];
        memcpy(buffer, inode, sizeof(INode));
        IORequest* req = new IORequest(buffer, FS_PAGE_SIZE, 1, logid, 0, {INODE_VA_OFFSET, (unsigned int)(inode_id)}, InodeCallbackWrite);
        
        // std::cout << "Submit IO Req" << std::endl;
        submit_io_request(req);
    };

    void persistInode(INode* inode, unsigned int logid) {
        _inode_map->persist(inode, inode->i_ino, logid);
    };

    // Original combined thread (kept for backward compatibility)
    void posix_iosubmit_thread() {
        while (true) {
            // if (NexFS::stop_flag) {
            //     return;
            // }
            IORequest* req = posix_queue.dequeue();
            if (req->rw == 0) {
                // printf("IO_PATH: Read Request dequeued from posix Q, Size: %d, RW: %d, Logid: %d, Offset: %d, VA: %lu %lu, buffer: %d\n", req->size, req->rw, req->logid, req->offset, req->va.inode, req->va.offset, req->buffer);
                assert(req->size == STORAGE_PAGE_SIZE);
                long long t1 = req->issue_cache();
                if (_cache->readPage(req->va, req->buffer)) {
                    req->issue_io();
                    // printf("POSIXQ: Read from cache. Time: %lld\n", t2 - t1);
                    req->issue_ssd();
                    req->complete_io();
                    io_completion_queue.insert(req->id, req);
                    // printf("IO_PATH: Read Finished At POSIX Queue. %lu %lu data read %d\n", req->va.inode, req->va.offset, req->buffer[0]);
                    continue;
                };
                long long t3 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
                if (!req->created_on_the_fly) {
                    PhyAddress lba = NexFS::getBlockAddress(req->va.inode,req->va.offset);
                    long long t4 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
                    if (lba.logid == readlogID[0] || lba.logid == readlogID[1] || lba.logid == readlogID[2]|| lba.logid == readlogID[3]) {
                        req->created_on_the_fly = true;
                    }
                    req->logid = (int)lba.logid;
                    req->offset = (int)lba.offset;
                }
                long long t5 = req->issue_io();
                NexFS::submit_io_request(req);
                // printf("IO_PATH: Read Request submitted to IO SQ, Size: %d, RW: %d, Logid: %d, Offset: %d, VA: %lu %lu, buffer: %d\n", req->size, req->rw, req->logid, req->offset, req->va.inode, req->va.offset, req->buffer);
            } else if (req->rw == 1) {
                // printf("Write to Cache, VA %lu %lu\n", req->va.inode, req->va.offset);
                long long t6 = req->issue_cache();
                _cache->writePage(req->va, req->buffer);
                long long t7 = req->issue_io();
                // printf("POSIXQ: Write to Cache. Time: %lld\n", t7 - t6);
                req->issue_ssd();
                req->complete_io();
                // printf("POSIXQ: Write to Cache Done, VA %lu %lu\n", req->va.inode, req->va.offset);
                io_completion_queue.insert(req->id, req);
            }
        }
    };

    // Separate thread for handling read requests only
    void posix_read_thread() {
        while (true) {
            IORequest* req = posix_queue.dequeue_read();
            // Handle read request
            // printf("IO_PATH: Read Request dequeued from posix read Q, Size: %d, RW: %d, Logid: %d, Offset: %d, VA: %lu %lu, buffer: %d\n", req->size, req->rw, req->logid, req->offset, req->va.inode, req->va.offset, req->buffer);
            assert(req->size == STORAGE_PAGE_SIZE);
            long long t1 = req->issue_cache();
            if (_cache->readPage(req->va, req->buffer)) {
                req->issue_io();
                req->issue_ssd();
                req->complete_io();
                io_completion_queue.insert(req->id, req);
                continue;
            };
            long long t3 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
            if (!req->created_on_the_fly) {
                PhyAddress lba = NexFS::getBlockAddress(req->va.inode, req->va.offset);
                long long t4 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
                if (lba.logid == readlogID[0] || lba.logid == readlogID[1] || lba.logid == readlogID[2] || lba.logid == readlogID[3]) {
                    req->created_on_the_fly = true;
                }
                req->logid = (int)lba.logid;
                req->offset = (int)lba.offset;
            }
            long long t5 = req->issue_io();
            NexFS::submit_io_request(req);
        }
    };

    // Separate thread for handling write requests only
    void posix_write_thread() {
        while (true) {
            IORequest* req = posix_queue.dequeue_write();
            // Handle write request
            // printf("Write to Cache from write thread, VA %lu %lu\n", req->va.inode, req->va.offset);
            long long t6 = req->issue_cache();
            _cache->writePage(req->va, req->buffer);
            long long t7 = req->issue_io();
            req->issue_ssd();
            req->complete_io();
            io_completion_queue.insert(req->id, req);
        }
    };

    bool pageExist(VirtAddress va) {
        return _cache->pageExist(va);
    };

    // NexFS::writePage - defined here after LRUPageCache is fully defined
    void writePage(VirtAddress va, char* buffer, bool is_gc) {
        _cache->writePage(va, buffer, is_gc);
    }
};




// add lock
// NOTE: writeCallbackLock serializes all allocation calls. Known bottleneck but required
// for correctness due to internal races in the allocation scheme.
std::mutex writeCallbackLock;

int NexFS::getFileAllocation(int inodeid, int biza_cnt) {
    writeCallbackLock.lock();
    int ans = _cache->_allocScheme->allocate_for_file2logid(inodeid, biza_cnt);
    writeCallbackLock.unlock();
    return ans;
}

void NexFS::run_misprediction_scan() {
    if (_cache == nullptr || _cache->_allocScheme == nullptr) return;
    _cache->_allocScheme->run_misprediction_scan();
}

void NexFS::print_mispredict_summary() {
    if (_cache == nullptr || _cache->_allocScheme == nullptr) return;
    _cache->_allocScheme->print_mispredict_summary();
}

off_t LRUPageCache::getCacheUsed() {
    return cacheUsed.load();
}

std::vector<int> LRUPageCache::get_clean_dirty_pages() {
    std::vector<int> res;
    res.push_back(clean_pages_num.load());
    res.push_back(dirty_pages_num.load());
    res.push_back(reclaimed_pages_num.load());
    return res;
};

void LRUPageCache::handleWriteReturn(IORequest* req) {
    WriteCallbackType type;
    writeCallbackMap.pop(req, type);
    int prev_access_count = 0;
    writeCntCallbackMap.pop(req, prev_access_count);
    // writeCallbackLock.unlock();
    if (type == WriteCallbackType::FORCED_EVICT) {
        if (!req->success) {
            PageNode* node = nullptr;
            cleanLock.lock();
            // assert(pageMap.find(req->va, node));
            if (!pageMap.find(req->va, node)) {
                printf("DEBUG: intermediate progress - cannot find page in the pageMap during write return (forced eviction)\n");
                // TODO fix this in future version
                addFreePage(0);
                freePageCV.notify_all();
                // dirtyLock.unlock();
                return;
            }
            node->dirty = true;
            
            insertPage(node, true);
            cleanLock.unlock();
            return;
        }
        PageNode* node = nullptr;
        cleanLock.lock();
        if (!pageMap.find(req->va, node)) {
            printf("DEBUG: intermediate progress - cannot find page in the pageMap during write return (forced eviction 2)\n");
            // TODO fix this in future version
            addFreePage(0);
            cleanLock.unlock();
            freePageCV.notify_all();
            // dirtyLock.unlock();
            return;
        }
        // assert(pageMap.find(req->va, node));
        pageMap.pop(req->va, node);
        if (node->access_count != prev_access_count) {
            NexFS::markInvalid(req->logid, req->offset);
            node->dirty = true;
            // add the page back to the dirty list
            pageMap.insert(req->va, node);
            
            insertPage(node, true);
            cleanLock.unlock();
            return;
            // return;
        }
        addFreePage(node->cache_offset);
        cleanLock.unlock();
        dirty_pages_num.fetch_sub(1);
        reclaimed_pages_num.fetch_add(1);
        freePageCV.notify_all();
        
    } else {
        // printf("DEBUG: intermediate progress - handle write return bg flush %lu LOW Water mark %lu\n", cacheUsed.load(), LOW_WATERMARK);
        PageNode* node = nullptr;
        // dirtyLock.lock();
        if (!pageMap.find(req->va, node)) {
            // dirtyLock.unlock();
            return;
        }
        // dirtyLock.lock();
        // printf("DEBUG: pop page va %u %u in hadle wr\n", req->va.inode, req->va.offset);
        cleanLock.lock();
        pageMap.pop(req->va, node);
        if (node->access_count != prev_access_count) {
            NexFS::markInvalid(req->logid, req->offset);
            node->dirty = true;
            // add the page back to the dirty list
            pageMap.insert(req->va, node);
            
            insertPage(node, true);
            cleanLock.unlock();
            return;
            // return;
        }
        printf("DEBUG: page poped\n");
        addFreePage(node->cache_offset);
        cleanLock.unlock();
        
        reclaimed_pages_num.fetch_add(1);
        dirty_pages_num.fetch_sub(1);
        freePageCV.notify_all();
    }
};

// using namespace NexFS;
// add mutex for get free page
off_t LRUPageCache::getFreePage() {
    off_t page = -1;
    std::unique_lock<std::mutex> lock(freePageLock);
    while (1) {
        if (freePages.size() > 0) {
            page = freePages.back();
            freePages.pop_back();
            // freePageLock.unlock();
            cacheUsed.fetch_add(16384, std::memory_order_relaxed);
            break;
        } else {
            page = cacheLastOffset.fetch_add(16384, std::memory_order_relaxed);
            if (page >= cacheSize) {
                cacheLastOffset.fetch_sub(16384, std::memory_order_relaxed);
                freePageCV.wait(lock);
            } else {
                cacheUsed.fetch_add(16384, std::memory_order_relaxed);
                break;
            }
        }
    }
   
    return page;
}

void LRUPageCache::addFreePage(off_t page) {
    long long t1 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    freePages.push_back(page);
    long long t2 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    cacheUsed.fetch_sub(16384, std::memory_order_relaxed);
}

LRUPageCache::LRUPageCache() {
    CACHE_PRINT_ERROR("THIS CONSTRUCTOR SHOULD NOT BE CALLED.");
    exit(1);
}

LRUPageCache::LRUPageCache(off_t size, std::string allocScheme) {
    // allocate memory for the cache
    dirty_pages_num = 0;
    reclaimed_pages_num = 0;
    clean_pages_num = 0;
    read_cache_hit = 0;
    read_cache_miss = 0;
    _cache = static_cast<char*>(NexFS::allocateAlignedBuffer(size));
    if (size % 16384 != 0) {
        CACHE_PRINT_ERROR("Cache size must be a multiple of 16384.");
        exit(1);
    }
    cacheSize = size;
    LOW_WATERMARK = (off_t)((double)size * 0.7);
    HIGH_WATERMARK = (off_t)((double)size * 0.8);
    cacheUsed.store(0);
    cacheLastOffset.store(0);
    if (allocScheme == "small_zone") {
        _allocScheme = new AllocationScheme(NexFS::AllocationScheme::AllocationSchemeType::ROUND_ROBIN_SMALL_ZONE);
    } else if (allocScheme == "large_zone") {
        _allocScheme = new AllocationScheme(NexFS::AllocationScheme::AllocationSchemeType::ROUND_ROBIN_LARGE_ZONE);
    } else if (allocScheme == "ground_truth" || allocScheme == "prediction" || allocScheme == "pretrained" || allocScheme == "drifted") {
        _allocScheme = new AllocationScheme(NexFS::AllocationScheme::AllocationSchemeType::GROUND_TRUTH);
    } else if (allocScheme == "prediction_nobw") {
        _allocScheme = new AllocationScheme(NexFS::AllocationScheme::AllocationSchemeType::PRED_NO_BW);
    } else if (allocScheme == "prediction_noiso") {
        _allocScheme = new AllocationScheme(NexFS::AllocationScheme::AllocationSchemeType::PRED_NO_ISO);
    } else if (allocScheme == "prediction_noow") {
        _allocScheme = new AllocationScheme(NexFS::AllocationScheme::AllocationSchemeType::PRED_NO_OW);
    } else if (allocScheme == "prediction_nosz") {
        _allocScheme = new AllocationScheme(NexFS::AllocationScheme::AllocationSchemeType::PRED_NO_SZ);
    } else if (allocScheme == "learning") {
        _allocScheme = new AllocationScheme(NexFS::AllocationScheme::AllocationSchemeType::LEARNING);
    } else if (allocScheme == "biza") {
        _allocScheme = new AllocationScheme(NexFS::AllocationScheme::AllocationSchemeType::BIZA);
    } else if (allocScheme == "ezns") {
        _allocScheme = new AllocationScheme(NexFS::AllocationScheme::AllocationSchemeType::eZNS);
    }
    else if  (allocScheme == "znsplus"){
        _allocScheme = new AllocationScheme(NexFS::AllocationScheme::AllocationSchemeType::ROUND_ROBIN_LARGE_ZONE);
    } else if (allocScheme == "be") {
        _allocScheme = new AllocationScheme(NexFS::AllocationScheme::AllocationSchemeType::BIZA_eZNS);
    } else if (allocScheme == "perfect_prediction") {
        _allocScheme = new AllocationScheme(NexFS::AllocationScheme::AllocationSchemeType::PERFECT_PREDICTION);
    }
    else {
        CACHE_PRINT_ERROR("Invalid baseline name." << allocScheme);
        // FS_PRINT_ERROR("Invalid baseline name.");
        exit(1);
    }
    // initialize the linked list
    clean_head = nullptr;
    clean_tail = nullptr;
    dirty_head = nullptr;
    dirty_tail = nullptr;
    // initialize the thread
    bgflushthread = std::thread(&LRUPageCache::backgroundFlushThread, this);
}

LRUPageCache::~LRUPageCache() {
    // free the cache
    free(_cache);
    // free all pages
    PageNode* cur = clean_head;
    while (cur) {
        PageNode* next = cur->next;
        delete cur;
        cur = next;
    }
    cur = dirty_head;
    while (cur) {
        PageNode* next = cur->next;
        delete cur;
        cur = next;
    }
}

bool LRUPageCache::readPage(VirtAddress va, char* buffer) {
    // check if the page is in the cache
    // No cleanLock needed: readPage only checks existence via pageMap.find(),
    // which has its own per-bucket locking. The LRU update is disabled, so
    // we never touch the linked list. Removing the global shared lock
    // eliminates read-side blocking from exclusive lock holders (writePage,
    // addPage, bgFlush, eviction).
    PageNode* node = nullptr;
    if (pageMap.find(va, node)) {
        read_cache_hit.fetch_add(1);
        return true;
    } else {
        read_cache_miss.fetch_add(1);
        return false;
    }
}

bool LRUPageCache::pageExist(VirtAddress va) {
    PageNode* node = nullptr;
    dirtyLock.lock();
    bool ret = pageMap.find(va, node);
    if (node && !node->dirty) {
        dirtyLock.unlock();
        return false;
    }
    dirtyLock.unlock();
    return ret;
}

void LRUPageCache::writePage(VirtAddress va, char* buffer, bool is_gc) {
    // check if the page is in the cache
    PageNode* node = nullptr;

    // Lockless fast path for GC: pageMap.find() is thread-safe (per-bucket locking).
    // node->dirty only transitions false→true (never back), so a lockless read
    // of dirty==true is always valid. Nodes come from a pool that is never freed.
    if (is_gc) {
        bool found = pageMap.find(va, node);
        if (found && node->dirty) {
            return;  // Already dirty — will be flushed to new zone.
        }
        if (!found) {
            return;  // Not in cache — GC data already on destination zone.
        }
        // Page is in cache but clean — need exclusive lock to mark dirty.
        // Fall through to the exclusive-lock path below.
    }

    // Lockless fast path for normal writes: if page is already dirty,
    // just bump access_count atomically and return. No lock needed since
    // dirty only transitions false→true and access_count is atomic.
    if (!is_gc && pageMap.find(va, node) && node->dirty) {
        node->access_count.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    // Slow path: need exclusive cleanLock to modify the linked list
    // (clean→dirty transition or new page insertion).
    long long t1 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    cleanLock.lock();
    if (pageMap.find(va, node)) {
        node->access_count.fetch_add(1, std::memory_order_relaxed);
        if(node->dirty) {
            cleanLock.unlock();
            return;
        }

        removePage(node);
        node->dirty = true;
        node->is_gc_dirty = is_gc;
        insertPage(node, true);
        cleanLock.unlock();
        clean_pages_num.fetch_sub(1);
        dirty_pages_num.fetch_add(1);
    } else {
        cleanLock.unlock();
        if (is_gc) {
            return;
        }
        addPage(va, buffer, true, is_gc);
    }
}

PageNode* nodepool = new PageNode[200000000];
std::atomic<int> pagenode_ctr{0};

void LRUPageCache::addPage(VirtAddress va, char* buffer, bool dirty, bool is_gc) {
    // allocate a new page
    // if (!dirty && cacheUsed.load() >= HIGH_WATERMARK) {
    //     // evict a clean page
    //     return;
    // }
    if (dirty) {
        dirty_pages_num.fetch_add(1);
    } else {
        clean_pages_num.fetch_add(1);
    }
    // add time measurement in microseconds
    long long t1 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    // printf("CLEANLOCK: add page %lu %lu\n", va.inode, va.offset);
    off_t page = getFreePage();
    cleanLock.lock();
    // printf("CLEANLOCK: in add page %lu %lu\n", va.inode, va.offset);
    long long t2 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    // printf("addPage get dirty lock, Time %lld\n", t2 - t1);
    PageNode* node = nullptr;
    if (pageMap.find(va, node)) {
        // dirtyLock.unlock();
        addFreePage(page);
        // printf("CLEANLOCK: add page 1 %lu %lu\n", va.inode, va.offset);
        if (node->dirty != dirty && dirty) {
            // remove the page from the clean list
            // printf("CLEANLOCK: add page 2 %lu %lu\n", va.inode, va.offset);
            removePage(node);
            // insert the page to the dirty list
            insertPage(node, true);
        }
        if (dirty) {
            // printf("DEBUG: add dirty page to cache %d %d %u %d %lu\n", va.inode, va.offset, page, buffer[0], cacheSize);
            node->access_count.fetch_add(1, std::memory_order_relaxed);
        } 
        // printf("CLEANLOCK: add page 3 %lu %lu\n", va.inode, va.offset);
        // printf("DEBUG: page already in cache %d %d %u %d %lu\n", va.inode,va.offset, node->cache_offset, buffer[0], cacheSize);
        cleanLock.unlock();
        long long t3 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
        // printf("addPage find page found, Time %lld\n", t3 - t2);
        return;
    }
    // node = new PageNode(page);
    // printf("CLEANLOCK: add page 4 %lu %lu\n", va.inode, va.offset);
    long long t4 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    // printf("addPage find page not found, Time %lld\n", t4 - t2);
    node = &nodepool[pagenode_ctr++];
    // node->cache_offset = page;
    if (pagenode_ctr >= 200000000) {
        CACHE_PRINT_ERROR("PageNode pool is full.");
        exit(1);
    }
    node->dirty = dirty;
    long long t5 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    // printf("addPage get free page, Time %lld\n", t5 - t4);
    
    long long t9 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    // printf("addPage insert to pageMap, Time %lld\n", t9 - t5);
    
    // assert(!pageMap.find(va, node));
    long long t10 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    // printf("addPage unlock dirty lock, Time %lld\n", t10 - t9);
    // cleanLock.unlock();
    
    // cleanLock.lock();
    
    // printf("DEBUG: write to cache %d %d %u %d %lu\n", va.inode,va.offset, page, buffer, cacheSize);
    pageMap.insert(va, node);
    // memcpy(&(_cache[page]), buffer, 16384);
    // printf("DEBUG: write done to cache %d %d %u %d %lu\n", va.inode,va.offset, page, buffer[0], cacheSize);
    long long t11 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    node->va = va;
    node->assigned_logid = -1;
    node->next = nullptr;
    node->prev = nullptr;
    node->dirty = dirty;
    node->is_gc_dirty = is_gc;
    if (dirty) {
        // printf("DEBUG: add dirty page to cache %d %d %u %d %lu\n", va.inode, va.offset, page, buffer[0], cacheSize);
        node->access_count.fetch_add(1, std::memory_order_relaxed);
    } 
    // TODO should make this atomic
    // insert the page to the cache
    // printf("DEBUG: add page to cache %d %d %u %d %lu\n", va.inode, va.offset, page, buffer[0], cacheSize);
    PageNode* head = nullptr;
    // assert(!pageMap.find(va, head));
    // printf("DEBUG: Insert to pageMap %lu %lu\n", va.inode, va.offset);
    long long t12 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    
    // dirtyLock.unlock();
    // dirtyLock.unlock();
    long long t6 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    // printf("addPage insert page, Time %lld\n", t6 - t5);
    // printf("time breakdown: %lld %lld %lld %lld %lld\n", t9 - t5, t10 - t9, t11 - t10, t12 - t11, t6 - t12);
    // printf("CLEANLOCK: add page 5 %lu %lu\n", va.inode, va.offset);
    insertPage(node, dirty);
    long long t7 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    // printf("addPage insert page done, Time %lld\n", t7 - t6);
    
    long long t8 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    // printf("CLEANLOCK: add page 6 %lu %lu\n", va.inode, va.offset);
    cleanLock.unlock();
    // printf("addPage unlock dirty lock, Time %lld\n", t8 - t7);
    // add the page to the hashmap
    // TODO: deal with the case where the page is already in the cache
    // assert(pageMap.find(va) == pageMap.end());
}


void LRUPageCache::evictPageAsync(PageNode* node, WriteCallbackType type) {
    // remove the page from the cache
    // printf("evict page\n");
    // removePage(node);
    // insertPage(node, false);
    // write the page to the storage device
    if (node->assigned_logid == -1) {
        CACHE_PRINT_ERROR("Page is not assigned to a log.");
        exit(1);
    }
    IORequest* req = new IORequest(&(_cache[node->cache_offset]), 16384, 1, node->assigned_logid, 0, node->va, IOCallbackWrite, true);
    int inode_category = getInodeCategory(node->va.inode);
    req->category = inode_category;
    req->is_gc_write = node->is_gc_dirty;  // Propagate GC flag from page node

    // printf("submit backgroud flushwrite io, va %lu %lu\n", node->va.inode, node->va.offset);
    if (!pageMap.find(node->va, node)) {
        // printf("DEBUG: cannot find page in the pageMap\n");
    } else {
    // assert(pageMap.find(node->va, node)); 
        NexFS::submit_io_request(req);
        // printf("Request sending from page cache flush, va = %lu %lu!!!!\n",    node->va.inode, node->va.offset);
        // add to the ontheflyWriteRequests
        // writeCallbackLock.lock();
        // ontheflyWriteRequests.push_back(req);
        // writeCallbackLock.unlock();
        writeCallbackMap.insert(req, type);
        writeCntCallbackMap.insert(req, node->access_count);
    }
}

void LRUPageCache::removePage(PageNode* node) {
    // printf("DEBUG: remove page %llu %llu\n", node->va.inode, node->va.offset);
    PageNode* expected_next = nullptr;
    PageNode* expected_prev = nullptr;
    
    while (true) {
        long long t1 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
        // node->nodeMutex.lock();
        // printf("DEBUG: got current lock\n");
        expected_next = node->next;
        expected_prev = node->prev;
        
        
        
        // printf("DEBUG: remove page got right locks\n");
        if (expected_next) {
            expected_next->prev = expected_prev;
        } else {
            if (!node->dirty) {
                // cleanLock.lock();
                clean_tail = expected_prev;
                // cleanLock.unlock();
            } else {
                // dirtyLock.lock();
                dirty_tail = expected_prev;
                // dirtyLock.unlock();
            }
        }

        if (expected_prev) {
            expected_prev->next = expected_next;
        } else {
            if (node->dirty) {
                // printf("DEBUG: remove page getting dirtylock\n");
                // dirtyLock.lock();
                dirty_head = expected_next;
                // dirtyLock.unlock();
            } else {
                // printf("DEBUG: remove page getting cleanlock\n");
                // cleanLock.lock();
                clean_head = expected_next;
                // cleanLock.unlock();
                // printf("DEBUG: remove page releasing cleanlock\n");
            }
        }

        long long t2 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
        // cleanLock.unlock();
        // printf("CLEANLOCK: remove page %lu Time: %lld\n", node->va.offset, t2 - t1);
        break;
    }
};

void LRUPageCache::insertPage(PageNode* node, bool dirty) {
    // acquire the lock for the head
    // printf("DEBUG: insert page %llu %llu %llu\n", node->va.inode, node->va.offset, dirty);
    PageNode* expected_head = nullptr;
    // if (dirty == false) {
    //     print("insert page into clean")
    // }

    {
        // cleanLock.lock();
        // printf("CLEANLOCK: insert page %lu\n", node->va.offset);
        long long t1 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
        // if (dirty) {
        //     dirtyLock.lock();
        // } else {
        //     // printf("DEBUG: insert page getting cleanlock\n");
        //     cleanLock.lock();
        // }
        // node->nodeMutex.lock();

        expected_head = dirty ? dirty_head : clean_head;

        // if already in the list
        // traverse the existing list
        // PageNode*cur = expected_head;
        // while (cur) {
        //     if (cur == node) {
        //         node->nodeMutex.unlock();
        //         if (dirty) {
        //             dirtyLock.unlock();
        //         } else {
        //             // printf("DEBUG: insert page removing cleanlock\n");
        //             cleanLock.unlock();
        //         }
        //         break;
        //     }
        //     cur = cur->next;
        // }
        // if (cur == node) {
        //     break;
        // }
        
        // if (expected_head && !expected_head->nodeMutex.try_lock()) {
        //     // node->nodeMutex.unlock();
        //     if (dirty) {
        //         dirtyLock.unlock();
        //     } else {
        //         // printf("DEBUG: insert page removing cleanlock\n");
        //         cleanLock.unlock();
        //     }
        //     continue;
        // }
    
        node->next = expected_head;
        node->prev = nullptr;
        if (expected_head == nullptr) {
            if (!dirty) {
                // cleanTailLock.lock();
                clean_tail = node;
                // cleanTailLock.unlock();
            } else {
                // dirtyTailLock.lock();
                dirty_tail = node;
                // dirtyTailLock.unlock();
            }
        } else {
            expected_head->prev = node;
        }

        if (dirty) {
            dirty_head = node;
        } else {
            clean_head = node;
        }

        // node->nodeMutex.unlock();
        // if (expected_head) {
        //     expected_head->nodeMutex.unlock();
        // }
        // if (dirty) {
        //     dirtyLock.unlock();
        // } else {
        //     // printf("DEBUG: insert page removing cleanlock\n");
        //     cleanLock.unlock();
        // }
        long long t2 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
        // cleanLock.unlock();
        // printf("CLEANLOCK: insert page %lu Time: %lld\n", node->va.offset, t2 - t1);
        // break;
    }
    PageNode* expected_tail = nullptr;
    // assert(pageMap.find(node->va, expected_tail));
};

void LRUPageCache::sync() {
    while (HIGH_WATERMARK >= cacheUsed.load() && dirty_pages_num.load() > 0) {
        cleanLock.lock();
        long long t1 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
        PageNode* cur = nullptr;
        int cnt = 0;
        while (dirty_tail && cnt < FLUSH_PAGE_BATCH_SIZE) {
            cur = dirty_tail;
            dirty_tail = cur->prev;
            // cur = dirty_tail;
            if (!dirty_tail) {
                dirty_head = nullptr;
            }
            cnt++;
        }
        if (dirty_tail && dirty_tail->next) {
            dirty_tail->next->prev = nullptr;
        }
        if (dirty_tail) {
            dirty_tail->next = nullptr;
        }
        long long t2 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
        cleanLock.unlock();
        while (cur) {
            cur->assigned_logid = _allocScheme->allocate_for_file2logid(cur->va.inode, cur->access_count);

            // PERFECT_PREDICTION: Hook for first eviction stats finalization
            if (_config->baseline_name == "perfect_prediction") {
                FileIOStatistics* stats = get_or_create_file_stats(cur->va.inode);
                if (!stats->first_eviction_occurred.load()) {
                    stats->first_eviction_time = public_get_current_time_microseconds();
                    finalize_pre_eviction_stats(cur->va.inode);
                    stats->first_eviction_occurred = true;
                }
            }

            evictPageAsync(cur, WriteCallbackType::FORCED_EVICT);
            cur = cur->next;
        }

        // sleep for 1 ms
        // std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

};


void LRUPageCache::backgroundFlushThread() {
    // lock the dirty list
    // tprintf("Page Cache BackGroundFlush Thread begin!\n");
    while(1) {
        // if (NexFS::stop_flag) {
        //     return;
        // }
        if (HIGH_WATERMARK < cacheUsed.load()) {
            while (cacheUsed.load() > LOW_WATERMARK) {
                // if (NexFS::stop_flag) {
                //     return;
                // }
                // dirtyLock.lock();
                // printf("DEBUG: background flush begin, try to evict batch\n");
                // at least 1/4 of the cache reserved for clean page read cache
                if (((float) clean_pages_num.load()) / (cacheSize / 16384) >= 0.5 && evictCleanPageNonBlock()) {
                    // printf("DEBUG: background flush evictbatch\n");
                    continue;
                }
                // printf("DEBUG: background flush evict block\n");
                cleanLock.lock();
                // printf("CLEANLOCK: evict dirty page1\n");
                long long t1 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
                
                PageNode* cur = nullptr;
                int cnt = 0;
                while (dirty_tail && cnt < FLUSH_PAGE_BATCH_SIZE) {
                    cur = dirty_tail;
                    dirty_tail = cur->prev;
                    // cur = dirty_tail;
                    if (!dirty_tail) {
                        dirty_head = nullptr;
                    }
                    cnt++;
                    // printf("DEBUG: evict dirty page %d %d\n", cur->va.inode, cur->va.offset);
                    // evictPageAsync(cur, WriteCallbackType::FORCED_EVICT);
                }
                if (dirty_tail && dirty_tail->next) {
                    dirty_tail->next->prev = nullptr;
                }
                if (dirty_tail) {
                    dirty_tail->next = nullptr;
                }
                // dirty_pages_num.fetch_sub(cnt);
                // dirtyLock.unlock();
                // printf("DEBUG: evict count %d\n", cnt);
                long long t2 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
                
                // printf("CLEANLOCK: bg flush evict dirty page get tail, Time %lld\n", t2 - t1);
                cleanLock.unlock();
                // printf("CLEANLOCK: evict dirty page2\n");
                int count = 0;
                while (cur) {
                    cur->assigned_logid = _allocScheme->allocate_for_file2logid(cur->va.inode, cur->access_count);

                    // PERFECT_PREDICTION: Hook for first eviction stats finalization
                    if (_config->baseline_name == "perfect_prediction") {
                        FileIOStatistics* stats = get_or_create_file_stats(cur->va.inode);
                        if (!stats->first_eviction_occurred.load()) {
                            stats->first_eviction_time = public_get_current_time_microseconds();
                            finalize_pre_eviction_stats(cur->va.inode);
                            stats->first_eviction_occurred = true;
                        }
                    }

                    evictPageAsync(cur, WriteCallbackType::FORCED_EVICT);
                    cur = cur->next;
                    count += 1;
                }
                // sleep for 1 ms
                // std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    }
    // FIXME: we should change this to parallel access
    // while (cur && cur != cur_) {
    //     PageNode* next = cur->next;
    //     cur_->assigned_logid = 1;
    //     evictPageAsync(cur, WriteCallbackType::FORCED_EVICT);
    //     cur = next;
}

#define CLEAN_EVICT_BATCH_SIZE 64

bool LRUPageCache::evictCleanPageNonBlock() {
    // evict the least recently used clean page
    // lock the clean list
    // printf("DEBUG: NonBlock evict clean page getting cleanlock %d %d\n", clean_head, clean_tail);
    // cleanLock.lock();
    // dirtyLock.lock();
    PageNode* cur = nullptr;
    // while(1) {
    // printf("CLEANLOCK: evict clean page-1\n");
    cleanLock.lock();
    // printf("CLEANLOCK: evict clean page0\n");
    // add time measurement in microseconds
    // long long t1 = chrono::duration_cast<chrono::microseconds(chrono::high_resolution_clock::now().time_since_epoch()).coun();
    long long t1 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    cur = clean_tail;
    if(clean_tail == nullptr) {
        // long long t2 = chrono::duration_cast<chrono::microseconds(chrono::high_resolution_clock::now().time_since_epoch())count();
        long long t2 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
        cleanLock.unlock();
        // printf("CLEANLOCK: evict clean page get tail failed,Time %lld\n", t2 - t1);
        // dirtyLock.unlock();
        return false;
    }
    clean_tail = cur->prev;
    // batch get clean pages
    int cnt = 1;
    // printf("CLEANLOCK: evict clean page1\n");
    while (cur && cnt < CLEAN_EVICT_BATCH_SIZE) {
        // PageNode* next = cur->prev;
        // cur->assigned_logid =_allocScheme->allocate_for_file2logid(cur->va.inode);
        // evictPageAsync(cur, WriteCallbackType::FORCED_EVICT);
        // cur = next;
        if (!clean_tail) {
            break;
        }
        cur = cur->prev;
        clean_tail = cur->prev;
        cnt++;
    }
    // printf("CLEANLOCK: evict clean page2\n");   
    if (clean_tail) {
        clean_tail->next = nullptr;
    } else {
        clean_head = nullptr;
    }
    // clean_tail = clean_tail->prev;
    // if (clean_tail) {
    //     clean_tail->next = nullptr;
    // } else {
    //     clean_head = nullptr;
    // }
    // long long t3 = chrono::duration_cast<chrono::microseconds(chrono::high_resolution_clock::now().time_since_epoch()).count();
    long long t3 = chrono::duration_cast<chrono::microseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
    PageNode* node = nullptr;
    while (cur) {
        // assert(pageMap.find(cur->va, node));
        if (!pageMap.find(cur->va, node)) {
            // printf("DEBUG: cannot find page in the pageMap\n");
            cur = cur->next;
            continue;
        }
        pageMap.pop(cur->va, node);
        clean_pages_num.fetch_sub(1);
        addFreePage(cur->cache_offset);
        reclaimed_pages_num.fetch_add(1);
        cur = cur->next;
    }
    // printf("CLEANLOCK: evict clean page3\n");
    cleanLock.unlock();
    return true;
}

// bool LRUPageCache::evictCleanPageBlock() {
//     // evict the least recently used clean page
//     // lock the clean list
//     // printf("DEBUG: Block evict clean page getting cleanlock %d %d\n", clean_head, clean_tail);
//     // cleanLock.lock();
//     PageNode* cur = nullptr;
//     while(1) {
//         cleanTailLock.lock();
//         cur = clean_tail;
//         if(clean_tail == nullptr) {
//             cleanTailLock.unlock();
//             break;
//         }
//         if (!clean_tail->nodeMutex.try_lock()) {
//             cleanTailLock.unlock();
//             continue;
//         }
//         if (clean_tail->prev && clean_tail->prev->nodeMutex.try_lock()) {
//             clean_tail->prev->next = nullptr;
//             clean_tail->nodeMutex.unlock();
//             clean_tail = clean_tail->prev;
//             cleanTailLock.unlock();
//             clean_tail->nodeMutex.unlock();
//             break;
//         } else if (clean_tail->prev) {
//             cleanTailLock.unlock();
//             clean_tail->nodeMutex.unlock();
//             continue;
//         } else {
//             if (cleanLock.try_lock()) {
//                 clean_head = nullptr;
//                 clean_tail = nullptr;
//                 cleanLock.unlock();
//                 cleanTailLock.unlock();
//                 break;
//             }
//         }
//     }
//     if (!cur) {
//         // printf("DEBUG: no page to evict\n");
//         // cleanLock.unlock();
//         return false;
//     }
//     // clean_head = clean_head->next;
//     // printf("DEBUG: evict clean page removing cleanlock\n");
//     // cleanLock.unlock();
//     addFreePage(cur->cache_offset);
//     // delete cur;
//     return true;
// }

// this is not thread safe
// void LRUPageCache::drop() {
//     // free all pages
//     // printf("DEBUG: drop clean page removing cleanlock\n");
//     cleanLock.lock();
//     PageNode* cur = clean_head;
//     while (cur) {
//         PageNode* next = cur->next;
//         pageMap.erase(cur->va);
//         addFreePage(cur->cache_offset);
//         // delete cur;
//         cur = next;
//     }
//     clean_head = nullptr;
//     cleanLock.unlock();
//     // clear the hashmap
//     // pageMap.clear();
// }

#endif