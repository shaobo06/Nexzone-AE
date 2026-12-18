#ifndef _ZONE_H
#define _ZONE_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <getopt.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <time.h>
#include <vector>
#include <cassert>
#include <map>
#include <unordered_map>
#include <thread>
#include <iterator>
#include <iostream>
#include <sstream>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <deque>
#include <iostream>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <string>
#include <cstdarg>

#include "nexus.h"
#include "hashmap/HashMap.h"


// #define USR_DIR "./include/zone/"
// #define BAD_BLOCK_FILE "bins/badblock_new.bin"
#define RESERVED_SUPERBLK 100
#define PAGES_PER_BLK 256
#define TOTAL_CHANNELS 16
#define READ_OP 0
#define WRITE_OP 1
#define ERASE_OP 2
#define END_OP -1
#define TIMEOUT -2
#define PAGE_SZ CFG_NAND_PAGE_SIZE
#define PAGE_SZ_META META_SIZE*4
#define BLK_SZ PAGE_SZ*PAGES_PER_BLK
#define BLK_SZ_META META_SIZE*4*PAGES_PER_BLK
// #define EMULATE_SDF_ACCESS 0
#define ESTIMATE_BW_PER_DIE 10

std::string USR_DIR = "./include/zone/";
std::string BAD_BLOCK_FILE = "bins/badblock_new.bin";
int EMULATE_SDF_ACCESS = 0;

char* g_writebuf = (char*)calloc(PAGE_SZ, sizeof(char));
char* g_readbuf = (char*)calloc(PAGE_SZ, sizeof(char));
char* g_metabuf = (char*)calloc(PAGE_SZ_META, sizeof(char));
std::atomic<int> global_req_id;
// std::mutex global_req_id_lock;



std::string get_timestamp() {
    auto now = std::chrono::system_clock::now();
    auto us = std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count();
    // auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    return "[" + std::to_string(us) + "] ";
}

// // tprintf function to print timestamped messages
void tprintf(const char* format, ...) {
    return;
    std::string timestamp = get_timestamp();
    std::cout << timestamp; // Print the timestamp

    va_list args;
    va_start(args, format);
    vprintf(format, args); // Print the formatted message
    va_end(args);

    // std::cout << std::endl; // Add a newline for better formatting
}

#include "utils.hpp"

// using namespace std;


namespace NexFS {
    class IORequest;
}

namespace zone {
    class Request;
}

namespace NexFS {
    // a global static counter
    static std::mutex global_req_id_lock;
    static std::atomic<int> global_req_id_atomic(0);
    int get_global_req_id() {
        return global_req_id_atomic.fetch_add(1);
    }
}

namespace NexFS {
    std::vector<zone::Request*> all_gc_requests;
}

namespace zone{

    // A threadsafe-queue.
    template <class T>
    class SafeQueue
    {
    public:
        SafeQueue(void)
            : q()
            , m()
            , c()
        {}
    
        ~SafeQueue(void)
        {
        }
    
        // Add an element to the queue.
        void enqueue(T t)
        {
            std::lock_guard<std::mutex> lock(m);
            q.push(t);
            c.notify_one();
        }
    
        // Get the "front"-element.
        // If the queue is empty, wait till a element is avaiable.
        T dequeue(void)
        {
            std::unique_lock<std::mutex> lock(m);
            while(q.empty())
            {
            // release lock as long as the wait and reaquire it afterwards.
            c.wait(lock);
            }
            T val = q.front();
            q.pop();
            return val;
        }
    
        int size(){
            return q.size();
        }
    
        private:
        std::queue<T> q;
        mutable std::mutex m;
        std::condition_variable c;
    };

    class Request{
        public:
        Request(u32 offset, PPA ppa, u32 size, int op, int zone_id, int write_ptr, char *buf, char *metabuf, int prio = 0){
            // printf("Request: %s, offset: %d, ppa: %s, size: %d, op: %d\n", id.c_str(), offset, ppa.to_string().c_str(), size, op);
            // add lock
            // global_req_id_lock.lock();
            this->id = global_req_id.fetch_add(1);
            // global_req_id_lock.unlock();
            this->offset = offset;
            this->ppa = ppa;
            this->size = size;
            this->op = op;
            this->zone_id = zone_id;
            this->write_ptr = write_ptr;
            this->buf = buf;
            this->metabuf = metabuf;
            this->uid = 0;
            // get the request issued time in microsecond
            this->time_request_issued = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            this->time_request_completed = 0;
            this->isgc = false;
            // this->time_reqeuest_issued = clock();
            this->prio = prio;
            this->zone_num_channels = 1;
        }
        int id;
        u32 offset;
        PPA ppa;
        u32 size;
        int ret;
        int op;
        int zone_id;
        int write_ptr;
        char *buf;
        char *metabuf;
        long long time_request_issued;
        long long time_request_completed;
        bool isgc;
        int uid;
        int prio;
        int zone_num_channels;
        void print_request(){
            // printf("Request: %d, offset: %d, ppa: %s, size: %d, op: %d, zone: %d, buffer: %d\n", id, offset, ppa.to_string().c_str(), size, op, zone_id, buf);
        }
        void request_completed(){
            this->time_request_completed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        }
    };

    struct DieProfiling {
        int read_bw;
        int write_bw;

    };

    class Die;
    // A threadsafe-queue.
    class SafeReqQueue{
        public:
        SafeReqQueue(Die* die, int max_q_depth = 32)
            : q()
            , m()
            , c_empty()
            , c_full()
        {
            this->die = die;
            this->max_q_depth = max_q_depth;
            // add absolute timestamp in us
            this->prev_refresh_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            this->lat_workload_timeslice = 0;
            this->bw_workload_timeslice = 0;
            this->other_workload_timeslice = 0;
        }

        ~SafeReqQueue(void)
        {
        }

        int size(){
            return 0;
            // return q.size();
        }

        void enqueue(Request* req);
        Request* dequeue(void);
        Request* try_pop_prio(int prio);
        Request* try_pop_prio_read(int prio);

        private:
            Die* die;
            std::deque<Request*> q;
            mutable std::mutex m;
            // mutable std::mutex m_full;
            std::condition_variable c_empty;
            std::condition_variable c_full;
            int max_q_depth;

            unsigned int prev_refresh_us;
            unsigned int lat_workload_timeslice;
            unsigned int bw_workload_timeslice;
            unsigned int other_workload_timeslice;

    };

    // A threadsafe-queue.
    class SafeSSDReqQueue{
        public:
        SafeSSDReqQueue(int size = 128)
            : q()
            , m()
            , c_empty()
            , c_full()
            , max_q_depth(size)
        {
        }

        ~SafeSSDReqQueue(void)
        {
        }

        int size(){
            return q.size();
        }

        void enqueue(NexFS::IORequest* req);
        NexFS::IORequest* dequeue(void);

        private:
        std::deque<NexFS::IORequest*> q;
        mutable std::mutex m;
        // mutable std::mutex m_full;
        std::condition_variable c_empty;
        std::condition_variable c_full;
        int max_q_depth;
    };

    // A threadsafe-queue.
    class SafeLimitedQueue {
        public:
        SafeLimitedQueue(int size = 128)
            : q()
            , m()
            , c_empty()
            , c_full()
            , max_q_depth(size)
        {
        }

        ~SafeLimitedQueue(void)
        {
        }

        int size(){
            return q.size();
        }

        void enqueue(Request* req);
        Request* dequeue(void);

        private:
        std::deque<Request*> q;
        mutable std::mutex m;
        // mutable std::mutex m_full;
        std::condition_variable c_empty;
        std::condition_variable c_full;
        int max_q_depth;
    };

    // A threadsafe-queue.
    class SafePOSIXReqQueue{
        public:
        SafePOSIXReqQueue(int size = 256)
            : q()
            , m()
            , c_empty()
            , c_full()
            , max_q_depth(size)
        {
        }

        ~SafePOSIXReqQueue(void)
        {
        }

        int size(){
            return q.size();
        }

        void enqueue(NexFS::IORequest* req);
        NexFS::IORequest* dequeue(void);

        private:
        std::deque<NexFS::IORequest*> q;
        mutable std::mutex m;
        // mutable std::mutex m_full;
        std::condition_variable c_empty;
        std::condition_variable c_full;
        int max_q_depth;
    };

    // A threadsafe-queue with GC write priority reduction using time-slice scheduling.
    // Regular writes get 3/4 of time-slice, GC writes get 1/4 (to avoid starvation).
    class SafePOSIXReqWQueue{
        public:
        SafePOSIXReqWQueue(int size = 128, int max_gc_writes = 64)
            : q_w(), q_r(), q_gc_w()
            , m()
            , c_empty()
            , c_full()
            , c_gc_full()
            , max_rq_depth(size / 2)
            , max_wq_depth(size / 2)
            , max_gc_wq_depth(max_gc_writes)
            , counter(0)
            , regular_write_timeslice(0)
            , gc_write_timeslice(0)
        {
            prev_refresh_us = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
        }

        ~SafePOSIXReqWQueue(void)
        {
        }

        int size(){
            return q_w.size() + q_r.size() + q_gc_w.size();
        }

        int gc_size(){
            return q_gc_w.size();
        }

        void enqueue(NexFS::IORequest* req);
        NexFS::IORequest* dequeue(void);
        NexFS::IORequest* dequeue_read(void);
        NexFS::IORequest* dequeue_write(void);

        private:
        std::deque<NexFS::IORequest*> q_w;       // Regular write requests (higher priority)
        std::deque<NexFS::IORequest*> q_r;       // Read requests
        std::deque<NexFS::IORequest*> q_gc_w;    // GC write requests (lower priority)
        mutable std::mutex m;
        // mutable std::mutex m_full;
        std::condition_variable c_empty;
        std::condition_variable c_empty_read;
        std::condition_variable c_empty_write;
        std::condition_variable c_full;
        std::condition_variable c_gc_full;        // For GC request limiting
        int max_rq_depth;
        int max_wq_depth;
        int max_gc_wq_depth;                      // Max GC writes allowed in queue
        int counter;

        // Time-slice tracking for fair scheduling (similar to SafeReqQueue)
        // Regular writes: factor 1 (full cost), GC writes: factor 4 (1/4 cost = more service)
        unsigned long long prev_refresh_us;
        unsigned int regular_write_timeslice;
        unsigned int gc_write_timeslice;
    };

    class SSD;
    class Die {
        public:
        Die(SSD* ssd, int chl_id, int die_id, int num_planes, int num_blocks){
            this->ssd = ssd;
            this->chl_id = chl_id;
            this->die_id = die_id;
            this->num_planes = num_planes;
            this->num_blocks_per_plane = num_blocks;
            this->free_block_list = std::vector<PPA>();
            this->req_queue = new SafeReqQueue(this);
            this->block_ptrs = std::map<int, std::atomic<int>>();

            this->open_nexus();
            // profiling metadata
            this->read_bw_prev = 0;
            this->write_bw_prev = 0;
            this->read_bw_curr = 0;
            this->write_bw_curr = 0;
            this->last_checkpoint_time = clock();
            this->io_thread = std::thread(&Die::launch_io_thread, this);
        }
        ~Die(){
            // this->free_block_list.clear();
        }
        void scan_free_blocks();
        int write_page(Request *req);
        int read_page(Request *req);
        int erase_block(Request *req);
        // int wait_for(Request *req);
        int wait_for_erase(int req_id);
        int stop();
        std::shared_timed_mutex die_block_adderase_lock;
        std::vector<PPA> get_free_block_list();
        PPA alloc_open_block();
        void append_free_block(PPA ppa);
        bool has_free_blocks();
        int open_nexus(){
            if (EMULATE_SDF_ACCESS == 1 || EMULATE_SDF_ACCESS == 2){
                return 0;
            }
            u16 instance = 0;
            int ret;
            char name[DEV_NAME_SIZE];
            snprintf(name, DEV_NAME_SIZE, "%s%d", NEXUS_DEV, instance);
            this->nexus_fd = open(name, O_RDWR);
            if (0 > this->nexus_fd) {
                perror("open nexus0");
                ret = ERROR;
                return ret;
            }
            return 0;
        }
        int size(){
            return 0;
            // return this->req_queue->size();
        }
        int get_block_ptr(int block_id);

        int free_blk_size(){
            return this->free_block_list.size();
        }

        int chl_id;
        int die_id;

        private:
            SSD *ssd;
            int num_planes;
            int num_blocks_per_plane;
            int nexus_fd;
            std::thread io_thread;
            SafeReqQueue* req_queue;
            CTSL::HashMap<int, Request*> erase_completion_queue{1889};
            // SafeQueue<Request*> completion_queue;
            std::vector<PPA> free_block_list;
            PPA open_block;
            void launch_io_thread();
            // profiling for this die
            int read_bw_prev;
            int write_bw_prev;
            int read_bw_curr;
            int write_bw_curr;
            clock_t last_checkpoint_time;
            std::map<int, std::atomic<int>> block_ptrs;
    };

    // a zone has multiple channels dies
    class Zone {
        public:
            Zone(int id, int num_channels, int num_dies_per_channel, int num_planes_per_die, int num_blocks_per_plane, int iso_level) : id(id), num_channels(num_channels), num_dies_per_channel(num_dies_per_channel), num_planes_per_die(num_planes_per_die), num_blocks_per_plane(num_blocks_per_plane), iso_level(iso_level){
                this->write_ptr = 0;
            }
            void scan_free_blocks();

            // append data to the zone; 
            int append(char* buffer, int uid){
                return this->handle_request(buffer, 0, WRITE_OP, false, uid);
            }
            int read(char* buffer, int offset, bool isgc = false, int uid = 0){
                // printf("Zone Read Request: %d, %d, %d\n", offset, isgc, uid);
                return this->handle_request(buffer, offset, READ_OP, isgc, uid);
            }
            int erase(){
                // loop through all dies and erase the blocks
                std::map<Die*, std::vector<int>> req_ids;
                for(auto it = this->blocks.begin(); it != this->blocks.end(); ++it){
                    Die* die = it->first;
                    std::vector<PPA>& blocks = it->second;
                    std::vector<int> req_ids_die;
                    for(auto const& ppa : blocks){
                        // TODO fix this
                        if (ppa.die != die->die_id){
                            continue;
                        }
                        Request *req = new Request(0, ppa, 0, ERASE_OP, this->id, 0, nullptr, nullptr, 0);
                        req->zone_num_channels = this->num_channels;
                        die->erase_block(req);
                        req_ids_die.push_back(req->id);
                    }
                    req_ids[die] = req_ids_die;
                }

                for(auto it = req_ids.begin(); it != req_ids.end(); ++it){
                    Die* die = it->first;
                    std::vector<int>& reqs = it->second;
                    for(auto const& req_id : reqs){
                        // wait for erase, and
                        die->wait_for_erase(req_id);
                        // die->append_free_block(req_id);
                    }
                    // add PPA to free block list
                    for (auto const& ppa : this->blocks[die]){
                        die->append_free_block(ppa);
                    }
                }
            }

            // optimization for fragmented zones
            int erase_up_until(int num_block){
                // loop through all dies and erase the blocks
                std::map<Die*, std::vector<int>> req_ids;
                int count = 0;
                for(auto it = this->blocks.begin(); it != this->blocks.end(); ++it){
                    count += 1;
                    if (count > num_block) {
                        break;
                    }
                    Die* die = it->first;
                    std::vector<PPA>& blocks = it->second;
                    std::vector<int> req_ids_die;
                    for(auto const& ppa : blocks){
                        // TODO fix this
                        if (ppa.die != die->die_id){
                            continue;
                        }
                        Request *req = new Request(0, ppa, 0, ERASE_OP, this->id, 0, nullptr, nullptr, 0);
                        req->zone_num_channels = this->num_channels;
                        die->erase_block(req);
                        req_ids_die.push_back(req->id);
                    }
                    req_ids[die] = req_ids_die;
                }
                
                for(auto it = req_ids.begin(); it != req_ids.end(); ++it){
                    Die* die = it->first;
                    std::vector<int>& reqs = it->second;
                    for(auto const& req_id : reqs){
                        // wait for erase, and 
                        die->wait_for_erase(req_id);
                        // die->append_free_block(req_id);
                    }
                    // add PPA to free block list
                    for (auto const& ppa : this->blocks[die]){
                        die->append_free_block(ppa);
                    }
                }
            }

            int get_size() {
                return this->num_channels * this->num_dies_per_channel * this->num_planes_per_die * this->num_blocks_per_plane * PAGES_PER_BLK;
            }

            int get_bw(){
                return this->num_channels * this->num_dies_per_channel * ESTIMATE_BW_PER_DIE;
            }

            int get_priority(){
                return this->iso_level;
            }

            /**
             * Get channel and die IDs for a given offset (without executing request)
             * Used to track which channel/die an IO request will go to
             * @param offset The page offset within the zone
             * @return pair of (channel_id, die_id)
             */
            std::pair<int, int> get_channel_die_for_offset(int offset) {
                int chl_offset = offset % this->num_channels;
                int die_offset = (offset / this->num_channels) % this->num_dies_per_channel;
                int chl_id = this->channels[chl_offset];
                Die *die = this->dies[chl_id][die_offset];
                int die_id = die->die_id;
                return {chl_id, die_id};
            }

            /**
             * Get channel and die IDs for a write operation (uses current write pointer)
             * @return pair of (channel_id, die_id)
             */
            std::pair<int, int> get_channel_die_for_write() {
                int offset = this->write_ptr.load();
                return get_channel_die_for_offset(offset);
            }

            int handle_request(char* buffer, int offset, int op, bool isgc = false, int uid = 0){
                // Map iso_level (inode_category) to scheduling priority:
                // category 1 (latency-critical) → priority 2 (highest, lowest cost)
                // category 2 (bandwidth) → priority 0 (same as noiso, reduces die contention for LC)
                // category 0 (default/noiso) → priority 0 (lowest)
                int prio = 0;
                if (iso_level == 1) prio = 2;       // latency-critical → highest
                // BW mapped to prio=0: uses FIFO enqueue + high time-slice cost
                int old_ptr = -1;
                if (op == WRITE_OP){
                    old_ptr = this->write_ptr.fetch_add(1);
                    offset =  old_ptr;
                }

                assert(offset >= 0);

                
                // convert offset into channel, die, plane, block, page
                // int page_offset = offset % PAGES_PER_BLK;
                // int blk_offset = (offset / PAGES_PER_BLK) % this->num_blocks_per_plane;
                // int plane_offset = (offset / PAGES_PER_BLK / this->num_blocks_per_plane) % this->num_planes_per_die;
                // int die_offset = offset / (PAGES_PER_BLK * this->num_blocks_per_plane * this->num_planes_per_die) % num_dies_per_channel;
                // int chl_offset = offset / (PAGES_PER_BLK * this->num_blocks_per_plane * this->num_planes_per_die * num_dies_per_channel);
                
                // if you want to swap page with channel
                int chl_offset = offset % this->num_channels;
                int die_offset = (offset / this->num_channels) % this->num_dies_per_channel;
                int page_offset = (offset / this->num_channels / this->num_dies_per_channel) % PAGES_PER_BLK;
                int plane_offset = (offset / this->num_channels / this->num_dies_per_channel / PAGES_PER_BLK) % this->num_planes_per_die;
                int blk_offset = (offset / this->num_channels / this->num_dies_per_channel / PAGES_PER_BLK / this->num_planes_per_die) % this->num_blocks_per_plane;

                // convert offset into PPA
                int chl_id = this->channels[chl_offset];
                Die *die = this->dies[chl_id][die_offset];
                int die_id = die->die_id;
                int plane_id = plane_offset;
                // TODO: handle multiple planes
                assert(plane_id == 0);
                int blk_id = this->blocks[die][blk_offset].blk;
                int page_id = page_offset;

                // std::cout << "DEBUG " << op << ": Chl: " << chl_id << ", Die: " << die_id << ", Plane: " << plane_id << ", Blk: " << blk_id << ", Page: " << page_id << std::endl;

                // tprintf("Offset: %d, Chl: %d, Die: %d, Plane: %d, Blk: %d, Page: %d\n", offset, chl_id, die_id, plane_id, blk_id, page_id);
                PPA ppa = PPA(chl_id, die_id, plane_id, blk_id, page_id);
                // printf("Zone handle_req reqid %d: %d, %d, %d, %d, %d\n", uid, chl_id, die_id, plane_id, blk_id, page_id);

                if (op == READ_OP){
                    Request *req = new Request(0, ppa, PAGE_SZ, READ_OP, this->id, offset, buffer, g_metabuf, prio);
                    req->uid = uid;
                    req->zone_num_channels = this->num_channels;
                    // printf("Read Request info %d, %d, %d, %d, %d\n", chl_id, die_id, plane_id, blk_id, page_id);
                    if (isgc){
                        req->isgc = true;
                        req->prio = 2;
                    }
                    req->print_request();
                    // printf("Read page uid %d started on channel %d die %d\n", uid, chl_id, die_id);
                    die->read_page(req);
                    // int retval = die->wait_for(req);
                    if (isgc){
                        return req->id;
                    }
                    return 0;
                    // return req->id;
                }
                else if (op == WRITE_OP){
                    Request *req = new Request(0, ppa, PAGE_SZ, WRITE_OP, this->id, offset, buffer, g_metabuf, prio);
                    req->uid = uid;
                    req->zone_num_channels = this->num_channels;
                    if (isgc){
                        req->isgc = true;
                        req->prio = 2;
                    }
                    // add time measurement
                    // auto start = std::chrono::high_resolution_clock::now();
                    // absolute timestamp
                    // auto time_diff = std::chrono::duration_cast<std::chrono::microseconds>(start - base_start_write_zone);
                    // printf("Write page started on channel %d die %d\n", chl_id, die_id);
                    die->write_page(req);
                    // int retval = die->wait_for(req);
                    // auto end = std::chrono::high_resolution_clock::now();
                    // std::chrono::duration<double> elapsed = end - start;
                    // time_diff = std::chrono::duration_cast<std::chrono::microseconds>(end - base_start_write_zone);
                    // printf("Write page done on channel %d die %d. Time taken: %f seconds, remaining size %d\n", chl_id, die_id, elapsed.count(), die->size());
                    return old_ptr;
                }
                std::cerr << "Invalid operation in Zone handle_req" << std::endl;
                return -1;
            }


            std::map<int, std::vector<Die*>> &get_dies(){
                return this->dies;
            }
            void set_dies(std::map<int, std::vector<Die*>> dies){
                this->dies = dies;
            }
            void set_channels(std::vector<int> channels){
                this->channels = channels;
            }
            std::vector<int> get_channels(){
                return this->channels;
            }
            void set_blocks(std::map<Die*, std::vector<PPA>> blocks){
                this->blocks = blocks;
            }
            int get_num_channels(){
                return this->num_channels;
            }
            int get_num_dies_per_channel(){
                return this->num_dies_per_channel;
            }
            int get_num_planes_per_die(){
                return this->num_planes_per_die;
            }
            int get_num_blocks_per_plane(){
                return this->num_blocks_per_plane;
            }
            int get_num_blocks(){
                return this->num_channels * this->num_dies_per_channel * this->num_planes_per_die * this->num_blocks_per_plane;
            }

        public:
            int id;
        private:
            int num_channels;
            int num_dies_per_channel;
            int num_planes_per_die;
            int num_blocks_per_plane;
            int iso_level;
            std::atomic<int> write_ptr;
            std::map<int, std::vector<Die*>> dies;
            std::vector<int> channels; 
            std::map<Die*, std::vector<PPA>> blocks;
    };

    class SSD {
    public:
        std::shared_timed_mutex ssd_lock;
        SSD(int num_channels, int num_dies_per_channel, int num_planes_per_die, int num_blocks_per_plane, int max_zones) : num_channels(num_channels), num_dies_per_channel(num_dies_per_channel), num_planes_per_die(num_planes_per_die), num_blocks_per_plane(num_blocks_per_plane){
            // TODO why is this here?
            // int num_zones = max_zones;
            global_req_id = 0;
            this->zones = std::vector<Zone*>();
            if (EMULATE_SDF_ACCESS == 1) {
                initialize_emulation_files(num_channels * num_dies_per_channel);
            }
            // make the following 
            std::vector<std::thread> threads;

            auto initialize_die = [this](int chl_id, int die_id) {
                this->dies[chl_id][die_id]->scan_free_blocks();
            };

            for (int chl_id = 0; chl_id < num_channels; chl_id++) {
                for (int die_id = 0; die_id < num_dies_per_channel; die_id++) {
                    Die* die = new Die(this, chl_id, die_id, this->num_planes_per_die, this->num_blocks_per_plane);
                    this->dies[chl_id].push_back(die);
                }
            }

            for (int chl_id = 0; chl_id < num_channels; chl_id++) {
                for (int die_id = 0; die_id < num_dies_per_channel; die_id++) {        
                    threads.emplace_back(initialize_die, chl_id, die_id);
                }
            }

            for (auto& thread : threads) {
                thread.join();
            }

            printf("SSD initialized with %d channels, %d dies per channel, %d planes per die, %d blocks per plane\n", num_channels, num_dies_per_channel, num_planes_per_die, num_blocks_per_plane);
            this->current_allocated_chl = 0;
        }

        Zone* get_zone(int zone_id){
            return this->zones[zone_id];
        }

        bool register_zone(Zone *zone){
            std::unique_lock<std::shared_timed_mutex> lock(this->ssd_lock);
            // allocate dies to the zone starting from the current_allocated_die and current_allocated_chl
            // remove the dies from the dies map after allocation
            int zone_num_channels = zone->get_num_channels();
            int zone_num_dies_per_channel = zone->get_num_dies_per_channel();
            int zone_num_blocks_per_die = zone->get_num_blocks_per_plane() * zone->get_num_planes_per_die();

            std::map<int, std::vector<Die*>> zone_dies;
            std::vector<int> zone_chls;
            std::map<Die*, std::vector<PPA>> zone_blocks;

            for(int allocated_chls = 0; allocated_chls < zone_num_channels; allocated_chls++){
                int chl_id = (this->current_allocated_chl + allocated_chls)%this->num_channels;
                for(int allocated_dies = 0; allocated_dies < zone_num_dies_per_channel; allocated_dies++){
                    int die_id = (this->current_allocated_die + allocated_dies)%this->num_dies_per_channel;
                    Die *die = this->dies[chl_id][die_id];
                    zone_dies[chl_id].push_back(die);
                    for(int blk_id = 0; blk_id < zone_num_blocks_per_die; blk_id++){
                        PPA ppa = die->alloc_open_block();
                        zone_blocks[die].push_back(ppa);
                        // FIXME: what if there is no enough block on the die ???
                        // printf("Allocate Chl: %d, Die: %d, Block: %d to Zone: %d\n", chl_id, die_id, ppa.blk, zone->id);
                    }
                }
                // printf("Pass Allocate\n");
                zone_chls.push_back(chl_id);
            }

            this->current_allocated_chl = (this->current_allocated_chl + zone_num_channels)%this->num_channels;
            this->current_allocated_die = (this->current_allocated_die + zone_num_dies_per_channel)%this->num_dies_per_channel;

            zone->set_dies(zone_dies);
            zone->set_channels(zone_chls);
            zone->set_blocks(zone_blocks);
            return true;
        }

        bool register_zone_begin_chl(Zone *zone, int chl_id){
            std::unique_lock<std::shared_timed_mutex> lock(this->ssd_lock);
            // allocate dies to the zone starting from the current_allocated_die and current_allocated_chl
            // remove the dies from the dies map after allocation
            int zone_num_channels = zone->get_num_channels();
            int zone_num_dies_per_channel = zone->get_num_dies_per_channel();
            int zone_num_blocks_per_die = zone->get_num_blocks_per_plane() * zone->get_num_planes_per_die();

            std::map<int, std::vector<Die*>> zone_dies;
            std::vector<int> zone_chls;
            std::map<Die*, std::vector<PPA>> zone_blocks;

            this->current_allocated_chl = chl_id;
            this->current_allocated_die = 0;

            for(int allocated_chls = 0; allocated_chls < zone_num_channels; allocated_chls++){
                int chl_id = (this->current_allocated_chl + allocated_chls)%this->num_channels;
                for(int allocated_dies = 0; allocated_dies < zone_num_dies_per_channel; allocated_dies++){
                    int die_id = (this->current_allocated_die + allocated_dies)%this->num_dies_per_channel;
                    Die *die = this->dies[chl_id][die_id];
                    zone_dies[chl_id].push_back(die);
                    for(int blk_id = 0; blk_id < zone_num_blocks_per_die; blk_id++){
                        PPA ppa = die->alloc_open_block();
                        zone_blocks[die].push_back(ppa);
                        // FIXME: what if there is no enough block on the die ???
                        // printf("Allocate Chl: %d, Die: %d, Block: %d to Zone: %d\n", chl_id, die_id, ppa.blk, zone->id);
                    }
                }
                // printf("Pass Allocate\n");
                zone_chls.push_back(chl_id);
            }

            this->current_allocated_chl = (this->current_allocated_chl + zone_num_channels)%this->num_channels;
            this->current_allocated_die = (this->current_allocated_die + zone_num_dies_per_channel)%this->num_dies_per_channel;

            zone->set_dies(zone_dies);
            zone->set_channels(zone_chls);
            zone->set_blocks(zone_blocks);
            return true;
        }

        bool register_zone_end_chl(Zone *zone, int chl_id){
            std::unique_lock<std::shared_timed_mutex> lock(this->ssd_lock);
            // allocate dies to the zone starting from the current_allocated_die and current_allocated_chl
            // remove the dies from the dies map after allocation
            int zone_num_channels = zone->get_num_channels();
            int zone_num_dies_per_channel = zone->get_num_dies_per_channel();
            int zone_num_blocks_per_die = zone->get_num_blocks_per_plane() * zone->get_num_planes_per_die();

            std::map<int, std::vector<Die*>> zone_dies;
            std::vector<int> zone_chls;
            std::map<Die*, std::vector<PPA>> zone_blocks;

            this->current_allocated_chl = chl_id;
            this->current_allocated_die = 3;
        

            for(int allocated_chls = 0; allocated_chls < zone_num_channels; allocated_chls++){
                int chl_id = (this->num_channels + this->current_allocated_chl - allocated_chls)%this->num_channels;
                for(int allocated_dies = 0; allocated_dies < zone_num_dies_per_channel; allocated_dies++){
                    int die_id = (this->num_dies_per_channel + this->current_allocated_die - allocated_dies)%this->num_dies_per_channel;
                    Die *die = this->dies[chl_id][die_id];
                    zone_dies[chl_id].push_back(die);
                    for(int blk_id = 0; blk_id < zone_num_blocks_per_die; blk_id++){
                        PPA ppa = die->alloc_open_block();
                        zone_blocks[die].push_back(ppa);
                        // FIXME: what if there is no enough block on the die ???
                        // printf("Allocate Chl: %d, Die: %d, Block: %d to Zone: %d\n", chl_id, die_id, ppa.blk, zone->id);
                    }
                }
                // printf("Pass Allocate\n");
                zone_chls.push_back(chl_id);
            }

            this->current_allocated_chl = (this->current_allocated_chl + zone_num_channels)%this->num_channels;
            this->current_allocated_die = (this->current_allocated_die + zone_num_dies_per_channel)%this->num_dies_per_channel;

            zone->set_dies(zone_dies);
            zone->set_channels(zone_chls);
            zone->set_blocks(zone_blocks);
            return true;
        }

        /**
         * Allocate zone to specific channel IDs (potentially non-contiguous)
         * Used for bandwidth-aware allocation
         *
         * @param zone - Zone to allocate
         * @param channel_ids - Specific channels to allocate (e.g., {0, 3, 7, 12})
         * @return true if successful, false if allocation failed
         */
        bool register_zone_specific_channels(Zone *zone, const std::vector<int>& channel_ids) {
            std::unique_lock<std::shared_timed_mutex> lock(this->ssd_lock);

            int zone_num_channels = zone->get_num_channels();
            int zone_num_dies_per_channel = zone->get_num_dies_per_channel();
            int zone_num_blocks_per_die = zone->get_num_blocks_per_plane() * zone->get_num_planes_per_die();

            // Validate input
            if (channel_ids.size() != (size_t)zone_num_channels) {
                printf("ERROR: Zone requires %d channels but %zu provided\n",
                       zone_num_channels, channel_ids.size());
                return false;
            }

            // Validate all channel IDs are valid
            for (int chl_id : channel_ids) {
                if (chl_id < 0 || chl_id >= this->num_channels) {
                    printf("ERROR: Invalid channel ID %d (valid range: 0-%d)\n",
                           chl_id, this->num_channels - 1);
                    return false;
                }
            }

            std::map<int, std::vector<Die*>> zone_dies;
            std::vector<int> zone_chls;
            std::map<Die*, std::vector<PPA>> zone_blocks;

            // Allocate dies from the specified channels
            for (int chl_id : channel_ids) {
                // For each specified channel, allocate required dies
                for (int allocated_dies = 0; allocated_dies < zone_num_dies_per_channel; allocated_dies++) {
                    int die_id = (this->current_allocated_die + allocated_dies) % this->num_dies_per_channel;
                    Die* die = this->dies[chl_id][die_id];
                    zone_dies[chl_id].push_back(die);

                    // Allocate blocks on this die
                    for (int blk_id = 0; blk_id < zone_num_blocks_per_die; blk_id++) {
                        PPA ppa = die->alloc_open_block();
                        zone_blocks[die].push_back(ppa);
                        // printf("BW-AWARE: Allocated Chl: %d, Die: %d, Block: %d to Zone: %d\n",
                        //        chl_id, die_id, ppa.blk, zone->id);
                    }
                }
                zone_chls.push_back(chl_id);
            }

            // Update current allocation pointer (use last channel + 1)
            // This maintains some round-robin behavior for fallback
            // if (!channel_ids.empty()) {
            //     int last_channel = *std::max_element(channel_ids.begin(), channel_ids.end());
            //     this->current_allocated_chl = (last_channel + 1) % this->num_channels;
            // }
            // this->current_allocated_die = (this->current_allocated_die + zone_num_dies_per_channel) % this->num_dies_per_channel;

            zone->set_dies(zone_dies);
            zone->set_channels(zone_chls);
            zone->set_blocks(zone_blocks);
            return true;
        }

        void req_completion(Request *req){
            // printf("Request %d completed. Request info: rw: %d, offset: %d, ppa: %s, size: %d\n", req->id, req->op, req->offset, req->ppa.to_string().c_str(), req->size);
            // this->completion_queue.enqueue(req);
            if (req->op == READ_OP){
                // printf("Read Request %d completed. Request info: rw: %d, offset: %d, ppa: %s, size: %d, uid %d\n", req->id, req->op, req->offset, req->ppa.to_string().c_str(), req->size, req->uid);
                this->read_completion_queue.enqueue(req);
            }
            else if (req->op == WRITE_OP){
                // printf("Write Request %d completed. Request info: rw: %d, offset: %d, ppa: %s, size: %d, uid %d\n", req->id, req->op, req->offset, req->ppa.to_string().c_str(), req->size, req->uid);
                this->write_completion_queue.enqueue(req);
            }
            else{
                assert(0);
            }
        }

        void gcread_completion(int req_id, Request *req){
            this->gcread_completion_queue.insert(req_id, req);
        }

        // Request* get_completion(){
        //     Request *req;
        //     req = this->completion_queue.dequeue();
        //     // printf("Request %d dequeued\n", req->id);
        //     req->print_request();
        //     req->request_completed();
        //     if (req->isgc){
        //         // printf("GC request %d completed\n", req->id);
        //         // remove the request from the NexFS::all_gc_requests
        //         NexFS::all_gc_requests.emplace_back(req);
        //     }
        //     return req;
        // }

        Request* get_read_completion(){
            Request *req;
            req = this->read_completion_queue.dequeue();
            // printf("Read Request %d dequeued\n", req->id);
            req->print_request();
            req->request_completed();
            if (req->isgc){
                // printf("GC request %d completed\n", req->id);
                NexFS::all_gc_requests.emplace_back(req);
            }
            return req;
        }

        Request* get_write_completion(){
            Request *req;
            req = this->write_completion_queue.dequeue();
            // printf("Write Request %d dequeued\n", req->id);
            req->print_request();
            req->request_completed();
            if (req->isgc){
                NexFS::all_gc_requests.emplace_back(req);
            }
            return req;
        }

        int get_completion_write_size() {
            return  this->write_completion_queue.size();
        }

        int get_completion_read_size() {
            return this->read_completion_queue.size();
        }

        Request* get_gcread_completion(int req_id){
            Request *req;
            bool success = this->gcread_completion_queue.pop(req_id, req);
            assert(success);
            req->request_completed();
            if (req->isgc){
                NexFS::all_gc_requests.emplace_back(req);
            }
            return req;
        }

        double free_space_percentage() {
            int free_space = 0;
            for(auto const& chl : this->dies){
                for(auto const& die : chl.second){
                    free_space += die->free_blk_size();
                }
            }
            int total_blks = this->num_channels * this->num_dies_per_channel * this->num_planes_per_die * this->num_blocks_per_plane;
            return (double) free_space / (double) total_blks;
        }

        std::vector<int> get_die_queue_size() {
            std::vector<int> die_queue_size;
            for(auto const& chl : this->dies){
                for(auto const& die : chl.second){
                    die_queue_size.push_back(die->size());
                }
            }
            return die_queue_size;
        }

        int get_num_blocks(){
            return this->num_channels * this->num_dies_per_channel * this->num_planes_per_die * this->num_blocks_per_plane;
        }

        int get_num_pages(){
            return this->num_channels * this->num_dies_per_channel * this->num_planes_per_die * this->num_blocks_per_plane * PAGES_PER_BLK + simulated_invalid_pages;
        }

        // Add simulated invalid pages to account for existing invalid data in SSD
        // Called when a zone is reclaimed to simulate pre-existing invalid data
        void add_simulated_invalid_pages(int pages) {
            simulated_invalid_pages += pages;
        }


        private:
            int num_channels;
            int num_dies_per_channel;
            int num_planes_per_die;
            int num_blocks_per_plane;
            int num_zones;
            int simulated_invalid_pages = 0;  // Simulates existing invalid data in SSD
            std::vector<Zone*> zones;
            std::map<int, std::vector<Die*>> dies;
            // SafeQueue<Request*> completion_queue;
            SafeLimitedQueue read_completion_queue{65536};
            SafeLimitedQueue write_completion_queue;
            CTSL::HashMap<int, Request*> gcread_completion_queue{1889};
            int current_allocated_chl;
            int current_allocated_die;

    };






};

#include "queue.hpp"
#include "die.hpp"

#endif