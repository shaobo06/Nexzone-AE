#ifndef UTILS_HPP
#define UTILS_HPP

#include <string>
#include <sstream>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <iostream>
#include <sys/time.h>
#include "zone.hpp"
#include <vector>
#include "include/experiment_config.hpp"

// #define EMULATE_FILE_PREFIX "./dies/file_die"
#define MAX_FILENAME_SIZE 256
// TODO should not hard-code this
#define DIE_PER_CHANNEL 4
#define DEBUG_PRINT(msg) // std::cout << "DEBUG UTILS: " << msg << std::endl;

std::string EMULATE_FILE_PREFIX = "./dies/file_die";

namespace zone {
    class PPA{
        public:
        PPA(){}
        PPA(u32 ppa){
            this->chl = ppa & ((1 << CH_BITS) - 1);
            this->die = (ppa >> (CH_BITS + EP_BITS + PL_BITS)) & ((1 << LN_BITS) - 1);
            this->pl = (ppa >> (CH_BITS + EP_BITS)) & ((1 << PL_BITS) - 1);
            this->blk = (ppa >> (CH_BITS + EP_BITS + PL_BITS + LN_BITS + PG_BITS)) & ((1 << BL_BITS) - 1);
            this->pg = (ppa >> (CH_BITS + EP_BITS + PL_BITS + LN_BITS)) & ((1 << PG_BITS) - 1);
            this->addr = ppa;
        }
        PPA(u32 chl, u32 die, u32 pl, u32 blk, u32 pg) : chl(chl), die(die), pl(pl), blk(blk), pg(pg){
            this->addr = this->chl |
                        (this->die << (CH_BITS+EP_BITS+PL_BITS)) |
                        (this->pl << (CH_BITS+EP_BITS)) |
                        (this->blk << (CH_BITS+EP_BITS+PL_BITS+LN_BITS+PG_BITS)) |
                        (this->pg << (CH_BITS+EP_BITS+PL_BITS+LN_BITS));
        };
        u32 chl, die, pl, blk, pg, addr;
        bool is_valid(){
            return this->chl >= 0 && this->die >= 0 && this->pl >= 0 && this->blk >= 0 && this->pg >= 0;
        }
        PPA operator+(int n){
            return PPA(this->chl, this->die, this->pl, this->blk, this->pg+n);
        }
        bool operator <(const PPA& rhs) const
        {
            return addr < rhs.addr;
        }
        std::string to_string(){
            std::stringstream ss;
            ss << "<Chl: " << this->chl << ", Die: " << this->die << ", Pl: " << this->pl << ", Blk: " << this->blk << ", Pg: " << this->pg << ", PPA: " << this->addr << ">";
            return ss.str();
        }
    };
};


std::vector<int> die_file_descriptors;

void initialize_emulation_files(int num_dies) {
    char filename[MAX_FILENAME_SIZE];
    for (int i = 0; i < num_dies; i++) {
        snprintf(filename, MAX_FILENAME_SIZE, "%s%d", EMULATE_FILE_PREFIX, i);
        // print file name
        // printf("File name: %s\n", filename);
        int fd = open(filename, O_CREAT | O_RDWR, 0666);
        if (fd < 0) {
            perror("Failed to create emulation file.");
            exit(1);
        }
        // int ret = ftruncate(fd, ((long long)CFG_NAND_BLOCK_NUM) * CFG_NAND_PAGE_NUM * CFG_NAND_PAGE_SIZE);
        int ret = 0;
        if (ret < 0) {
            perror("Failed to truncate emulation file.");
            exit(1);
        }
        die_file_descriptors.push_back(fd);
    }
}

char* str_concat(char *s1, char *s2)
{
    char *result = (char*)malloc(strlen(s1) + strlen(s2) + 1); // +1 for the null-terminator
    // in real code you woulu check for errors in malloc here
    strcpy(result, s1);
    strcat(result, s2);
    return result;
}

char* str_concat(const char *s1, const char *s2){
    return str_concat((char *)s1, (char *)s2);
}

void* parse_read_file(char* filename, u32 *file_len)
{
    int fd = ERROR;
    struct stat filestat;
    void* memaddr = NULL;
    u32 MAX_SIZE = PAGE_SIZE*1024;

    /*get file length, now for data within 4k, larger data is under verifing and to be continued... */
    if ((0 > stat(filename, &filestat) || (MAX_SIZE < filestat.st_size))) {
        perror("stat");
        return (void*)ERROR;
    } else {
        *file_len = filestat.st_size;
    }

    memaddr = malloc(*file_len);
    if (NULL == memaddr) {
        perror("malloc");
        return (void*)ERROR;
    }
    
    /* open file */
    fd = open(filename, O_RDONLY);
    if (0 > fd) {
        perror("open fd");
        free(memaddr);
        return (void*)ERROR;
    }

    /* read file */
    if (*file_len != read(fd, memaddr, *file_len)) {
        perror("read fd");
        free(memaddr);
        close(fd);
        return (void*)ERROR;
    }
    
    close(fd);
    return memaddr;
}

u16* read_badbin(){
    char* path = str_concat(USR_DIR.c_str(), BAD_BLOCK_FILE.c_str());
    u32 file_len;
    auto badbin = (u16*)parse_read_file(path, &file_len);	
    free(path);
    if(badbin == NULL) {
        printf("read file failed\n");
        exit(0);
    }

    if(file_len < CFG_NAND_BLOCK_NUM * CFG_NAND_LUN_NUM * CFG_NAND_CHANNEL_NUM / 8) {
        printf("file length is too short. \n");
        free(badbin);
        exit(0);
    }
    return badbin;
}

int read_nvme_reg32(int devid, u32 offset, u32 *regval)
{
    int result = 0;
    int fd;
    int cmd = NEXUS_IOCTL_RD_REG;
    char name[DEV_NAME_SIZE];
    struct rdmem_stru cmd_para;

    memset(&cmd_para, 0, sizeof(cmd_para));
    cmd_para.length = sizeof(u32);
    cmd_para.mem_addr = offset;   //which register
    cmd_para.pdata = regval;

    snprintf(name, DEV_NAME_SIZE, "%s%d", NEXUS_DEV, devid);
    fd = open(name, O_RDWR);
    if (0 > fd) {
        printf("open %s fail", name);
        return 1;
    }
    
    if (ioctl(fd, cmd, &cmd_para) < 0) {
        printf("ioctl %s error\n", name);
        result = 1;
        goto close_fd;
    }

close_fd:
    close(fd);
    return result;  
}

// add a global timer and initialize to current time
auto base_start_write_zone = std::chrono::high_resolution_clock::now();
// static struct timeval global_timer;

int write_data_ppa(int nexus_fd, int devid, u32 nsid, u32 ppa, u16 qid, int nlb, char *buf, char *metabuf, int zone_num_channels = 1) {
    // printf("write data ppa parameters %d %d %u %u %d %d %d %d\n", nexus_fd, devid, nsid, ppa, qid, nlb, buf, metabuf);
    if(EMULATE_SDF_ACCESS == 1){
        // std::this_thread::sleep_for(std::chrono::microseconds(0));
        // std::this_thread::sleep_for(std::chrono::microseconds(894));
        zone::PPA ppa_obj = zone::PPA(ppa);
        int die_id = ppa_obj.die;
        int channel_id = ppa_obj.chl;
        int fd = die_file_descriptors[channel_id * 4 + die_id];
        // DEBUG_PRINT("WRITING TO DIE: " << channel_id * 4 + die_id << " PAGE: " << ppa_obj.pg << " BLOCK: " << ppa_obj.blk << " DATA: " << std::hex << ((int*)buf)[0] << std::dec);
        // printf("WRITING TO DIE: %d PAGE: %d BLOCK: %d DATA: %d\n", channel_id * 4 + die_id, ppa_obj.pg, ppa_obj.blk, ((int*)buf)[0]);
        // printf("File descriptor: %d\n", fd);
        // printf("Size of buf: %d\n", CFG_NAND_PAGE_SIZE);
        auto write_time = std::chrono::high_resolution_clock::now();
        // absolute timestamp
        auto time_diff = std::chrono::duration_cast<std::chrono::microseconds>(write_time - base_start_write_zone);
        lseek(fd, ppa_obj.pg * CFG_NAND_PAGE_SIZE + ppa_obj.blk * CFG_NAND_PAGE_NUM * CFG_NAND_PAGE_SIZE, SEEK_SET);
        // add time measurement in microsecond
        clock_t start = clock();
        int byte_written = write(fd, buf, CFG_NAND_PAGE_SIZE);
        clock_t end = clock();
        double time_diff1 = double(end - start) / CLOCKS_PER_SEC;
        // printf("WRITE FINISHED< BYTES WRITTEN: %d, OFFSET: %d, DATA: %x", byte_written, ppa_obj.pg * CFG_NAND_PAGE_SIZE + ppa_obj.blk * CFG_NAND_PAGE_NUM * CFG_NAND_PAGE_SIZE, ((int*)buf)[0]);
        // printf("Time taken in microsecond: %f, absolute timestamp %d, byte_written %d, fd %d, CHL %d. DIE %d, offset %lu\n", time_diff1, time_diff.count(), byte_written, fd, channel_id, die_id, ppa_obj.pg * CFG_NAND_PAGE_SIZE + ppa_obj.blk * CFG_NAND_PAGE_NUM * CFG_NAND_PAGE_SIZE);
        return 0;
    } else if (EMULATE_SDF_ACCESS == 2){
        // Channel-scaled latency: wider zones process IOs faster due to
        // channel interleaving.  Single-channel zones (small_zone / no_pred)
        // incur an additional bus-contention penalty.
        int lat = 894 / zone_num_channels;
        if (zone_num_channels <= 1) lat += 300;
        std::this_thread::sleep_for(std::chrono::microseconds(lat));
        return 0;
    }

    /* basic function for writing pages */
    int cmd = NEXUS_IOCTL_PPA_SYNC;
    struct nvme_ppa_command cmd_para;

    memset(&cmd_para, 0 , sizeof(cmd_para));
    cmd_para.apptag = qid;  //default qid
    cmd_para.nsid = nsid;    //default nsid
    cmd_para.appmask =  ADDR_FIELDS_SHIFT_EP; // default EP mode
    cmd_para.control = NVME_SINGLE_PLANE;
    cmd_para.nlb = nlb;

    // if(nlb > 16) {
    //     cmd_para.appmask = ADDR_FIELDS_SHIFT_CH;
    // }

    if ((cmd_para.nlb + 1) == 4) {
        cmd_para.control = NVME_SINGLE_PLANE;  
    }
    else if ((cmd_para.nlb + 1) == 8) {
        cmd_para.control = NVME_DUAL_PLANE;  
    }
    else if ((cmd_para.nlb + 1) == 16) {
        cmd_para.control = NVME_QUART_PLANE;  
    }

    
    cmd_para.start_list = (u64)ppa;
    cmd_para.opcode = nvme_cmd_wrppa;
    cmd_para.prp1 = (s64)buf;
    cmd_para.metadata = (s64)metabuf;

    struct timeval start_time, end_time;
    gettimeofday(&start_time, NULL);
    int ret;
    ret = ioctl(nexus_fd, cmd, &cmd_para);

    // close(nexus_fd);

    gettimeofday(&end_time, NULL);
    // printf("%s, Time taken: %ld us\n", zone::PPA(ppa).to_string().c_str(), (end_time.tv_sec - start_time.tv_sec) * 1000000 + end_time.tv_usec - start_time.tv_usec);
    return ret;
}


int read_data_ppa(int nexus_fd, int devid, u32 nsid, u32 ppa, u16 qid, int nlb, char *buf, char *metabuf, int zone_num_channels = 1) {
    // printf("read data ppa parameters %d %d %u %u %d %d %d %d\n", nexus_fd, devid, nsid, ppa, qid, nlb, buf, metabuf);
    if(EMULATE_SDF_ACCESS == 1){
        std::this_thread::sleep_for(std::chrono::microseconds(0));
        // std::this_thread::sleep_for(std::chrono::microseconds(200));
        zone::PPA ppa_obj = zone::PPA(ppa);
        int die_id = ppa_obj.die;
        int channel_id = ppa_obj.chl;
        int fd = die_file_descriptors[channel_id * 4 + die_id];
        lseek(fd, ppa_obj.pg * CFG_NAND_PAGE_SIZE + ppa_obj.blk * CFG_NAND_PAGE_NUM * CFG_NAND_PAGE_SIZE, SEEK_SET);
        read(fd, buf, CFG_NAND_PAGE_SIZE);
        // printf("READING FROM DIE: %d PAGE: %d BLOCK: %d DATA: %x\n", channel_id * 4 + die_id, ppa_obj.pg, ppa_obj.blk, ((int*)buf)[0]);
        // printf("READING FROM DIE: %d PAGE: %d BLOCK: %d DATA: %d OFFSET: %d\n", channel_id * 4 + die_id, ppa_obj.pg, ppa_obj.blk, ((int*)buf)[0], ppa_obj.pg * CFG_NAND_PAGE_SIZE + ppa_obj.blk * CFG_NAND_PAGE_NUM * CFG_NAND_PAGE_SIZE);
        return 0;
    } else if (EMULATE_SDF_ACCESS == 2){
        int lat = 200 / zone_num_channels;
        if (zone_num_channels <= 1) lat += 300;
        std::this_thread::sleep_for(std::chrono::microseconds(lat));
        return 0;
    }
    int cmd = NEXUS_IOCTL_PPA_SYNC;
    struct nvme_ppa_command cmd_para;

    memset(&cmd_para, 0 , sizeof(cmd_para));
    cmd_para.apptag = qid;  //default
    cmd_para.nsid = nsid;  //default
    cmd_para.appmask = ADDR_FIELDS_SHIFT_EP; // default EP mode
    cmd_para.nlb = nlb;

    cmd_para.start_list = (u64)ppa;
    cmd_para.opcode = nvme_cmd_rdppa;

    cmd_para.prp1 = (s64)buf;
    cmd_para.metadata = (s64)metabuf;
    
    struct timeval start_time, end_time;
    gettimeofday(&start_time, NULL);
    int ret;
    ret = ioctl(nexus_fd, cmd, &cmd_para);

    gettimeofday(&end_time, NULL);
    // printf("%s, Time taken: %ld us\n", zone::PPA(ppa).to_string().c_str(), (end_time.tv_sec - start_time.tv_sec) * 1000000 + end_time.tv_usec - start_time.tv_usec);
    
    return ret;

}


// return 0: success
int ersppa_sync(int nexus_fd, int devid, u32 nsid, u32 ppa_addr, u16 qid, u16 nlb){
    if(EMULATE_SDF_ACCESS == 1){
        std::this_thread::sleep_for(std::chrono::microseconds(0));
        // std::this_thread::sleep_for(std::chrono::microseconds(2000));
        zone::PPA ppa_obj = zone::PPA(ppa_addr);
        int die_id = ppa_obj.die;
        int channel_id = ppa_obj.chl;
        int fd = die_file_descriptors[channel_id * 4 + die_id];
        lseek(fd, ppa_obj.pg * CFG_NAND_PAGE_SIZE + ppa_obj.blk * CFG_NAND_PAGE_NUM * CFG_NAND_PAGE_SIZE, SEEK_SET);
        char* buf = (char*)malloc(CFG_NAND_PAGE_SIZE);
        memset(buf, 0, CFG_NAND_PAGE_SIZE);
        write(fd, buf, CFG_NAND_PAGE_SIZE);
        free(buf);
        return 0;
    } else if (EMULATE_SDF_ACCESS == 2){
        // std::this_thread::sleep_for(std::chrono::microseconds(0));
        std::this_thread::sleep_for(std::chrono::microseconds(2000));
        return 0;
    }
    int cmd = NEXUS_IOCTL_PPA_SYNC;
    struct nvme_ppa_command cmd_para; 
    
    memset(&cmd_para, 0, sizeof(cmd_para));
    cmd_para.opcode = nvme_cmd_ersppa;
    cmd_para.nsid = nsid;
    cmd_para.apptag = qid;
    cmd_para.nlb = nlb;// either 0 for 1 PPA, or 15 for one PPA_list for all 16x CH, or 63 for one PPA_list for all 16x CH and all planes (2x or 4x)
    cmd_para.start_list = ppa_addr;

    int ret;

    ret = ioctl(nexus_fd, cmd, &cmd_para);

    return ret;  
}



int skip_maskchannel(u32 ppa_addr, u16 channel_mask)
{
    int status = GOOD_PPA;
    struct physical_address addr;
    u16 ch, mark;
    
    addr.ppa = ppa_addr;
    ch = addr.nand.ch;  
    mark = 1 << ch;
    
    if((mark & channel_mask) != 0){
        status = GOOD_PPA;
    } else {
        status = BAD_PPA;
    }
    return status;
}

int skip_badblk(u32 ppa_addr, u16 *badbin)
{
    u16 ch;
    int status = GOOD_PPA;
    struct physical_address addr;
    u16 *badmark;
    u16 mark, blk, lun;
  
    addr.ppa = ppa_addr;
    ch = addr.nand.ch;  
    blk = addr.nand.blk;
    lun = addr.nand.lun;    
    mark = 1 << ch;
    /* skip bad block */
    if(badbin){
        badmark = badbin + ((CFG_NAND_BLOCK_NUM - 1) - blk) * LUN_NUM;
        
        /* to check this channel if bad block */
        if(badmark[lun] & mark){
            status = BAD_PPA;
        }else{
            status = GOOD_PPA;
        }        
    }
    return status;
}


int skip_ppa(u32 ppa_addr, u16 *badbin, u16 channel_mask)
{
    int flag = GOOD_PPA;
    
    flag = skip_badblk(ppa_addr, badbin);
    if (flag == BAD_PPA) {
        return flag;
    }
    
    flag = skip_maskchannel(ppa_addr, channel_mask);
    if (flag == BAD_PPA) {
        return flag;
    }

    return flag;
}


#endif