#ifndef BARRIER_H
#define BARRIER_H
#include <iostream>
#include <thread>
#include <vector>
#include <mutex>
#include <condition_variable>


class NexBarrier {
private:
    int count;
    int total;
    std::mutex mtx;
    std::condition_variable cv;

public:
    NexBarrier(int n) : count(n), total(n) {}

    void wait() {
        std::unique_lock<std::mutex> lock(mtx);
        count--;
        // printf("count: %d\n", count);
        if (count == 0) {
            count = total;
            // printf("reset count: %d\n", count);
            cv.notify_all(); 
        } else {
            cv.wait(lock);
        }
    }

    void permanent_reduce() {
        std::unique_lock<std::mutex> lock(mtx);
        total--;
        count--;
        // printf("count: %d\n", count);
        if (count == 0) {
            count = total;
            // printf("reset count: %d\n", count);
            cv.notify_all(); 
        }
    }
};

#endif