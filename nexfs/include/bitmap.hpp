#ifndef BITMAP_H
#define BITMAP_H

#include <shared_mutex>
#include <bitset>

using namespace std;

namespace NexFS {
    class BitMap {
    public:
        // the entire bitmap share one lock
        std::shared_timed_mutex lock;
        vector<bool>* bitmap;
        int size;
        BitMap(int b_size) {
            // one char is 8 bits
            this->size = b_size;
            this->bitmap = new vector<bool>(b_size, false);
        }

        ~BitMap() {
            delete[] bitmap;
        }

        void set_bit(int index) {
            std::unique_lock<std::shared_timed_mutex> lock(this->lock);
            (*bitmap)[index] = true;
        }

        void clear_bit(int index) {
            std::unique_lock<std::shared_timed_mutex> lock(this->lock);
            (*bitmap)[index] = false;
        }

        bool test_bit(int index) {
            std::shared_lock<std::shared_timed_mutex> lock(this->lock);
            return (*bitmap)[index];
        }
        
    };
}

#endif