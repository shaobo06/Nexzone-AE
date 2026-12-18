#ifndef ZONEPOOL_H
#define ZONEPOOL_H

#include <include/log.hpp>
#include <shared_mutex>

// For now, we only implement one linked list for the zone pool
// to optimize the performance , we should support parallel accesses

namespace NexFS {
    class ZonePool {
    public:
        ZonePool();
        // ZonePool(SSD* ssd, int num_zones);
        ~ZonePool();
        // get a zone from the pool
        // Zone* getZone();
        // return a zone to the pool
        // void returnZone(Zone* zone);
        void addLog(Log* log) {
            _zone_pool_lock.lock();
            logs.push_back(log);
            _zone_pool_lock.unlock();
        };
        void removeLog(Log* log) {
            _zone_pool_lock.lock();
            for (int i = 0; i < logs.size(); i++) {
                if (logs[i] == log) {
                    logs.erase(logs.begin() + i);
                    break;
                }
            }
            _zone_pool_lock.unlock();
        };
        int findMatchLog(int bandWidth, int priority, int size, int invalid_ratio) {
            // shared_lock
            _zone_pool_lock.lock_shared();
            int logId = -1;
            for (int i = 0; i < logs.size(); i++) {
                if (logs[i]->logMeta.log_bw >= bandWidth 
                    && logs[i]->logMeta.log_priority == priority 
                    && logs[i]->logMeta.log_size >= size 
                    && logs[i]->logMeta.log_invalid_ratio - 10 <= invalid_ratio <= logs[i]->logMeta.log_invalid_ratio + 10) {
                    logId = i;
                    break;
                }
            }
            _zone_pool_lock.unlock_shared();
            return logId;
        };
    private:
        // SSD* _ssd;
        // int _num_zones;
        std::vector<Log*> logs;
        // read/write lock
        std::shared_timed_mutex _zone_pool_lock;
        // std::vector<bool> _zone_used;
    };
}

#endif