#ifndef DENTRY_H
#define DENTRY_H

#include <string>
#include <vector>
#include <memory.h>
#include <include/zone/hashmap/HashMap.h>
#include <assert.h>

#define MAX_FILENAME_SIZE_NEXFS 248


// #define ERROR_MSG "DEntry Error: "
// #define PRINT_ERROR(msg) std::cerr << ERROR_MSG << msg << std::endl;


namespace NexFS {
    /**  File System Data Structures **/

    enum class FileType {
        FILE,
        DIRECTORY
    };

    // size of FileData is 256 bytes
    class FileData {
        public:
            char filename[MAX_FILENAME_SIZE_NEXFS];
            int inode_number;
            FileType file_type; // 0 - file, 1 - directory
    };

    /* Storage Layout of DEntry */
    // 16 FileData entries, each of size 256 bytes

    class PhyAddress {
    public:
        unsigned int logid;
        unsigned int offset;
        // Implement the equality operator
        bool operator==(const PhyAddress& other) const {
            return logid == other.logid && offset == other.offset;
        }
        bool operator!=(const PhyAddress& other) const {
            return logid != other.logid || offset != other.offset;
        }
    };

    struct VirtAddress {
    public:
        unsigned int inode;
        unsigned int offset;
        // Implement the equality operator
        bool operator==(const VirtAddress& other) const {
            return inode == other.inode && offset == other.offset;
        }
        bool operator!=(const VirtAddress& other) const {
            return inode != other.inode || offset != other.offset;
        }
    };

    class FileDataBlock {
        public:
            FileData file_data_blocks[32];
    };

    class DataPointerBlock {
        public:
            PhyAddress data_blocks[512];
    };

    class IndirectPointerBlock {
        public:
            int data_block_ids[1024];
    };

    unsigned int get_pageid(unsigned int offset) {
        return offset >> 2;
    };
    
    unsigned int get_pageoffset(unsigned int offset) {
        return (offset & 0x3);
    };

    unsigned int construct_offset(unsigned int storage_page_offset, unsigned int page_offset) {
        assert(page_offset < 4);
        return (storage_page_offset << 2) | (page_offset);
    };
}

namespace std {
    template <>
    struct hash<NexFS::VirtAddress> {
        std::size_t operator()(const NexFS::VirtAddress& va) const {
            return std::hash<unsigned int>()(va.inode) * 3 + std::hash<unsigned int>()(va.offset);
        }
    };
    template <>
    struct hash<NexFS::PhyAddress> {
        std::size_t operator()(const NexFS::PhyAddress& pa) const {
            return std::hash<unsigned int>()(pa.logid) * 3 + std::hash<unsigned int>()(pa.offset);
        }
    };
}

// if we need to accelerate directory lookup

#endif