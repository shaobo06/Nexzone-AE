#ifndef DIE_HPP
#define DIE_HPP


// #include "zone.hpp"
// #include "utils.hpp"
#include <chrono>
#include <ctime>

// using namespace zone;
// namespace zone {
// need to be thread safe
int zone::Die::write_page(Request *req){
    assert(req->ppa.die == (unsigned int) this->die_id);
    assert(req->op == WRITE_OP);
    // print the queue size in writeppa
    // printf("DEQUEUE: Die %d, Chl %d, Queue Size: %d\n", this->die_id, this->chl_id, this->req_queue.size());
    // add time measurement
    // auto start = std::chrono::high_resolution_clock::now();
    clock_t start = clock();
    this->req_queue->enqueue(req);
    // auto end = std::chrono::high_resolution_clock::now();
    clock_t end = clock();
    // printf("Write request enqueueed. Die %d, Chl %d\n", this->die_id, this->chl_id);
    // time diff in micorsec
    // auto time_diff = std::chrono::duration_cast<std::chrono::microseconds>(end - start);
    double time_diff = double(end - start) / CLOCKS_PER_SEC;
    // printf("Enqueue time: %f\n", time_diff);
    return 0;
}

// need to be thread safe
int zone::Die::read_page(Request *req){
    assert(req->ppa.die == (unsigned int) this->die_id);
    assert(req->op == READ_OP);
    // req->print_request();
    // printf("Read request enqueueed. Die %d, Chl %d\n", this->die_id, this->chl_id);
    this->req_queue->enqueue(req);
    return 0;
}

int zone::Die::erase_block(Request *req){
    assert(req->ppa.die == (unsigned int) this->die_id);
    assert(req->op == ERASE_OP);
    this->req_queue->enqueue(req);
    return 0;
}

int zone::Die::wait_for_erase(int req_id){
    Request* ret_req;
    bool success;
    success = this->erase_completion_queue.pop(req_id, ret_req);
    // append_free_block(ret_req->ppa);
    // printf("Success: %d, req_id: %d, lpa: %d\n", success, ret_req->id, ret_req->lpa);
    assert(success);
    assert(ret_req != NULL);
    ret_req->request_completed();
    NexFS::all_gc_requests.emplace_back(ret_req);
    return ret_req->ret;
    // return ret_req->ret;
}


int zone::Die::stop(){
    while(this->io_thread.joinable()){
        this->io_thread.join();
    }
    return 0;
}

void zone::Die::launch_io_thread(){
    int devid = 0;
    u32 nsid = 1;
    u16 qid = 1;
    int nlb = 3;
    while(true){
        Request* req = this->req_queue->dequeue();
        clock_t start = clock();
        if(req->op == WRITE_OP){
            auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()
            ).count();
            req->ret = write_data_ppa(this->nexus_fd, devid, nsid, req->ppa.addr, qid, nlb, req->buf, req->metabuf, req->zone_num_channels);
            this->block_ptrs[req->ppa.blk].fetch_add(1);
            this->ssd->req_completion(req);
            
        } else if(req->op == READ_OP){
            req->ret = read_data_ppa(this->nexus_fd, devid, nsid, req->ppa.addr, qid, nlb, req->buf, req->metabuf, req->zone_num_channels);
            if (req->isgc) {
                this->ssd->gcread_completion(req->id, req);
            } else {
                this->ssd->req_completion(req);
            }
        }
        else if(req->op == ERASE_OP){
            req->ret = ersppa_sync(this->nexus_fd, devid, nsid, req->ppa.addr, qid, nlb);
            this->erase_completion_queue.insert(req->id, req);
        }
    }
}

void zone::Die::scan_free_blocks(){
    int devid = 0;
    u32 nsid = 1;
    u16 qid = 1;
    int nlb = 0;

    int flag = GOOD_PPA;

    // u32 channel; 
    u16 channel_mask = 0xffff;

    u16* badbin = read_badbin();
    // read_nvme_reg32(devid, CHANNEL_COUNT, &channel);

    assert(this->num_blocks_per_plane * this->num_planes <= (CFG_NAND_BLOCK_NUM - RESERVED_SUPERBLK) * CFG_NAND_PLANE_NUM);
    int blocks_allocated = 0;
    for(int i_blk = 0; i_blk <= (CFG_NAND_BLOCK_NUM - RESERVED_SUPERBLK) - 1; i_blk++) {
        if(blocks_allocated >= this->num_blocks_per_plane * this->num_planes) {
            break;
        }
        for(auto pl_val =0; pl_val < this->num_planes; pl_val++) {
            if(blocks_allocated >= this->num_blocks_per_plane * this->num_planes) {
                break;
            }
            PPA ppa = PPA(this->chl_id, this->die_id, pl_val, i_blk, 0);
            // printf("Allocated: %ld\n", ppa);
            flag = skip_ppa(ppa.addr, badbin, channel_mask);
            if(flag == BAD_PPA) {
                // printf("Bad: %ld\n", ppa);
                // printf("Chl: %d, Die: %d, Bad: %s\n", this->chl_id, this->die_id, PPA(ppa).to_string().c_str());
                continue;
            }
            else {
                // printf("Chl: %d, Die: %d, Allocated: %s\n", this->chl_id, this->die_id, ppa.to_string().c_str());
                ersppa_sync(this->nexus_fd, devid, nsid, ppa.addr, qid, nlb);
                this->free_block_list.push_back(ppa);
                blocks_allocated++;
            }
        }
    }
    // this->free_block_list.erase(this->free_block_list.begin());
    // this->free_block_list_ptr = 0;
}

std::vector<PPA> zone::Die::get_free_block_list(){
    return this->free_block_list;
}

PPA zone::Die::alloc_open_block(){
    // lock with die_block_adderase_lock 
    std::unique_lock<std::shared_timed_mutex> lock(this->die_block_adderase_lock);
    if(this->free_block_list.size() > 0){
        this->open_block = this->free_block_list[0];
        this->free_block_list.erase(this->free_block_list.begin());
        // Skip block 3 on channel 0, die 0, plane 0.
        if (this->open_block.chl == 0 && this->open_block.die == 0 && this->open_block.pl == 0 && this->open_block.blk == 3){
            this->open_block = this->free_block_list[0];
            this->free_block_list.erase(this->free_block_list.begin());
        }
    }
    else
        this->open_block = PPA(-1, -1, -1, -1, -1);
    PPA ppa = this->open_block;
    this->block_ptrs[ppa.blk].store(0);
    return ppa;
}

void zone::Die::append_free_block(PPA ppa){
    std::unique_lock<std::shared_timed_mutex> lock(this->die_block_adderase_lock);
    this->free_block_list.push_back(ppa);
}

bool zone::Die::has_free_blocks(){
    return this->free_block_list.size() > 0;
}

int zone::Die::get_block_ptr(int block_id){
    return this->block_ptrs[block_id];
}
// }
#endif
