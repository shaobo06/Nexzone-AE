#ifndef STORAGE_DEVICE_H
#define STORAGE_DEVICE_H

#include <string>
#include <mutex>
#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h> // For close, lseek, pread, pwrite
#include <stdexcept> // For std::runtime_error
#include <cstring>   // For strerror
#include <cerrno>    // For errno

#define TEST_FILE_PATH "./test_file"
#define TEST_FILE_SIZE 10LL * 1024*1024*1024


namespace NexFS {
    class StorageDevice {
    public:
        StorageDevice();
        // size is in KB, to avoid integer overflow
        StorageDevice(std::string filename, off_t size);
        ~StorageDevice();
        void readPage(int lpa, char* buffer);
        void writePage(int lpa, char* buffer);
        void* allocateAlignedBuffer(off_t size);
        void freeAlignedBuffer(void* buffer);

    private:
        // currently, we implement it as a O_Direct File
        std::string filename;
        int fd;
        int base;
        int used;
        // type of the storage device
        // type == 0: a direct-io file
        int type;
        int max_blocks;
        std::mutex storageMutex;
    };
}

#endif
