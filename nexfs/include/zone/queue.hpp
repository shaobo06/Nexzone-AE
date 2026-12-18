#ifndef SAFE_QUEUE
#define SAFE_QUEUE

#include <queue>
#include <mutex>
#include <condition_variable>
#include "zone.hpp"
#include <include/zone/utils.hpp>
using namespace zone;


// Add an element to the queue.
void SafeReqQueue::enqueue(Request* req)
{
    std::unique_lock<std::mutex> lock(m);
    // print q size
    // tprintf("ENQUEUE: Die %d, Chl %d, Queue Size: %d\n", this->die->die_id, this->die->chl_id, q.size());

    // check and block when the queue is full
    while(q.size() >= this->max_q_depth){
        // printf("DEBUG: wait for req queue\n");
        c_full.wait(lock);
    }
    // Sort reads before writes for all priorities — ensures reads are
    // never blocked behind writes in the per-die queue. Preserves intra-block
    // write page order for correctness.
    if(req->op == WRITE_OP){
        auto it = q.begin();
        while (it != q.end() && ((*it)->op == READ_OP || (!((*it)->ppa.blk == req->ppa.blk && (*it)->ppa.pg > req->ppa.pg))) ) {
            ++it;
        }
        q.insert(it, req);
    }
    else{
        // Insert reads before all writes
        auto it = q.begin();
        while (it != q.end() && ((*it)->op == READ_OP) ) {
            ++it;
        }
        q.insert(it, req);
    }
    c_empty.notify_all();
}

Request* SafeReqQueue::try_pop_prio(int prio) {
    for (auto it = q.begin(); it != q.end(); ++it){
        if ((*it)->prio == prio){
            Request* val = *it;
            q.erase(it);
            c_full.notify_all();
            return val;
        }
    }
    return nullptr;
}

Request* SafeReqQueue::try_pop_prio_read(int prio) {
    for (auto it = q.begin(); it != q.end(); ++it){
        if ((*it)->prio == prio && (*it)->op == READ_OP){
            Request* val = *it;
            q.erase(it);
            c_full.notify_all();
            return val;
        }
    }
    return nullptr;
}

unsigned int time_slice_add_value(Request* req, unsigned int prio){
    // Lower cost = more service (higher effective priority)
    // prio 2 (LC): lowest cost → most service  (read=50, write=223)
    // prio 0 (BW/noiso/ezns): highest cost → least service (read=400, write=1788)
    // With BW mapped to prio=0, only two priority levels remain.
    if (req->op == WRITE_OP){
        if (prio == 2) return 223;       // LC write: 894/4
        else return 894 * 2;             // BW/noiso/ezns: 2x base cost
    }
    else{
        if (prio == 2) return 50;        // LC read: 200/4
        else return 200 * 2;             // BW/noiso/ezns: 2x base cost
    }
}

// Get the "front"-element.
// If the queue is empty, wait till a element is avaiable.
Request* SafeReqQueue::dequeue(void)
{
    std::unique_lock<std::mutex> lock(m);
    // while(q.empty() || (q.front()->op == WRITE_OP && q.front()->ppa.pg != this->die->get_block_ptr(q.front()->ppa.blk)))
    while(q.empty())
    {
    // release lock as long as the wait and reaquire it afterwards.
        // printf("DEBUG: wait for req queue\n");
        c_empty.wait(lock);
    }
    // Request* val = q.front();
    // if the current time is larger than the time of the first request in the queue, then return the request
    unsigned int cur_time = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    if (cur_time > prev_refresh_us + 4 * 1000 * 1000){
        // printf("DEBUG: refresh the timeslice\n");
        lat_workload_timeslice = 0;
        bw_workload_timeslice = 0;
        other_workload_timeslice = 0;
        prev_refresh_us = cur_time;
    }
    // Anti-burst cap: normalize and bound time-slice leads so no priority
    // can get too far ahead. This prevents BW write bursts that cause tail
    // latency spikes for LC reads.
    {
        unsigned int min_ts = lat_workload_timeslice;
        if (bw_workload_timeslice < min_ts) min_ts = bw_workload_timeslice;
        if (other_workload_timeslice < min_ts) min_ts = other_workload_timeslice;
        lat_workload_timeslice -= min_ts;
        bw_workload_timeslice -= min_ts;
        other_workload_timeslice -= min_ts;
        const unsigned int MAX_LEAD = 500;
        if (lat_workload_timeslice > MAX_LEAD) lat_workload_timeslice = MAX_LEAD;
        if (bw_workload_timeslice > MAX_LEAD) bw_workload_timeslice = MAX_LEAD;
        if (other_workload_timeslice > MAX_LEAD) other_workload_timeslice = MAX_LEAD;
    }
    // Fast path: always serve LC/GC reads (prio=2) first.
    // LC writes go through time-slice to avoid over-throttling BW and creating
    // excess LC throughput (which causes self-contention at the tail).
    // In noiso/ezns (all prio=0), this is a no-op since nothing has prio=2.
    {
        Request* lc_read = try_pop_prio_read(2);
        if (lc_read != nullptr) {
            lat_workload_timeslice += time_slice_add_value(lc_read, 2);
            return lc_read;
        }
    }
    // Time-slice weighted fair queuing for remaining requests
    if (lat_workload_timeslice <= bw_workload_timeslice && lat_workload_timeslice <= other_workload_timeslice){
        Request* res = try_pop_prio(2);
        if (res != nullptr){
            lat_workload_timeslice += time_slice_add_value(res, 2);
            return res;
        } else if (bw_workload_timeslice <= other_workload_timeslice){
            res = try_pop_prio(1);
            if (res != nullptr){
                bw_workload_timeslice += time_slice_add_value(res, 1);
                return res;
            } else {
                res = try_pop_prio(0);
                if (res != nullptr){
                    other_workload_timeslice += time_slice_add_value(res, 0);
                    return res;
                }
            }
        } else {
            res = try_pop_prio(0);
            if (res != nullptr){
                other_workload_timeslice += time_slice_add_value(res, 0);
                return res;
            } else {
                res = try_pop_prio(1);
                if (res != nullptr){
                    bw_workload_timeslice += time_slice_add_value(res, 1);
                    return res;
                }
            }
        }
    } else if (bw_workload_timeslice <= lat_workload_timeslice && bw_workload_timeslice <= other_workload_timeslice){
        Request* res = try_pop_prio(1);
        if (res != nullptr){
            bw_workload_timeslice += time_slice_add_value(res, 1);
            return res;
        } else if (lat_workload_timeslice <= other_workload_timeslice){
            res = try_pop_prio(2);
            if (res != nullptr){
                lat_workload_timeslice += time_slice_add_value(res, 2);
                return res;
            } else {
                res = try_pop_prio(0);
                if (res != nullptr){
                    other_workload_timeslice += time_slice_add_value(res, 0);
                    return res;
                }
            }
        } else {
            res = try_pop_prio(0);
            if (res != nullptr){
                other_workload_timeslice += time_slice_add_value(res, 0);
                return res;
            } else {
                res = try_pop_prio(2);
                if (res != nullptr){
                    lat_workload_timeslice += time_slice_add_value(res, 2);
                    return res;
                }
            }
        }
    } else {
        Request* res = try_pop_prio(0);
        if (res != nullptr){
            other_workload_timeslice += time_slice_add_value(res, 0);
            return res;
        } else if (lat_workload_timeslice <= bw_workload_timeslice){
            res = try_pop_prio(2);
            if (res != nullptr){
                lat_workload_timeslice += time_slice_add_value(res, 2);
                return res;
            } else {
                res = try_pop_prio(1);
                if (res != nullptr){
                    bw_workload_timeslice += time_slice_add_value(res, 1);
                    return res;
                }
            }
        } else {
            res = try_pop_prio(1);
            if (res != nullptr){
                bw_workload_timeslice += time_slice_add_value(res, 1);
                return res;
            } else {
                res = try_pop_prio(2);
                if (res != nullptr){
                    lat_workload_timeslice += time_slice_add_value(res, 2);
                    return res;
                }
            }
        }
    }
}




#endif
