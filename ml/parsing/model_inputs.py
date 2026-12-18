import numpy as np
import pandas as pd
import ray
import json
import scipy
import os
from intervaltree import Interval, IntervalTree


def str2index(key_ops, key):
    return float(key_ops.index(key))

@ray.remote
def parse_ml_features_for_files(thread_id, shared_files_ref, shared_data_ref, shared_blk_mapping_ref, shared_blk_files_ref, shared_op_ref, file_range, tot_start_time, tot_end_time):
    # files = ray.get(shared_files_ref)
    # data = ray.get(shared_data_ref)
    # key_ops = ray.get(shared_op_ref)
    
    ############### the testing probes ################
    total_io_traffic = 0
    total_storage_footprint = 0
    total_numlpas = 0
    total_numfiles = 0
    original_entrophys = []
    sampled_entrophys = []
    # sample_rate = 0.1
    ###################################################

    print(f"Thread {thread_id} : Processing files {file_range[0]} to {file_range[1]}")

    files = list(shared_files_ref.keys())
    data = shared_data_ref
    key_ops = shared_op_ref

    # these need to be put into parser arguments
    data_flush_period = 15
    data_delay_to_next_sync_threshold = 5
    block_size = 2 * 1024 * 1024

    all_input_features = []
    all_output_features = []
    all_file_lifetimes = []

    testing_input_features = []
    testing_output_features = []
    testing_file_lifetimes = []

    # parse the files in the file range
    for i in range(file_range[0], file_range[1]):
        if i % 1000 == 0:
            print(f"Thread {thread_id} : Processing {i - file_range[0]} / {file_range[1] - file_range[0]} files")
        # find the corresponding blk files
        file_fullname =  shared_files_ref[files[i]]
        blk_reqs = []
        for blk_file in shared_blk_mapping_ref:
            blk_filename = shared_blk_mapping_ref[blk_file]
            if file_fullname.endswith(blk_filename):
                blk_reqs = shared_blk_files_ref[int(blk_file)]
                break
        blk_reqs = np.array(blk_reqs)

        # calculate the output bandiwdth
        file = float(files[i])
        # print(data.keys())
        data_file = data[file]

        # cap the blk_req and data_file to the start and end time
        # print(tot_end_time)
        if len(blk_reqs) != 0:
            blk_reqs = blk_reqs[(blk_reqs[:, 0] <= tot_end_time)] 
        if len(data_file) != 0:
            data_file = data_file[(data_file[:, 0] <= tot_end_time)]
            tmp_data = data_file[(data_file[:, 0] >= tot_start_time)]
            if len(tmp_data) == 0:
                continue
        
        if len(data_file) == 0:
            continue
        all_read_writes = data_file[(data_file[:, 1] == str2index(key_ops,"read")) | (data_file[:, 1] == str2index(key_ops,"write")) | (data_file[:, 1] == str2index(key_ops,"pread64")) | (data_file[:, 1] == str2index(key_ops,"pwrite64"))]
        total_io_traffic += np.sum(all_read_writes[:, 3])
        # calculate storaeg footprint (unique read/write)
        # all_writes = data_file[(data_file[:, 1] == str2index(key_ops,"write")) | (data_file[:, 1] == str2index(key_ops,"pwrite64"))]
        # total_storage_footprint += np.sum(all_writes[:, 3])

        sizes = all_read_writes[:, 3].astype(int)
        offsets = all_read_writes[:, 4].astype(int)

        ranges = [(offset, offset + size) for offset, size in zip(offsets, sizes)]

        ranges.sort()

        merged_ranges = []
        for start, end in ranges:
            if len(merged_ranges) == 0 or merged_ranges[-1][1] < start:
                merged_ranges.append([start, end])
            else:
                merged_ranges[-1][1] = max(merged_ranges[-1][1], end)
        
        total_storage_footprint += sum(end - start for start, end in merged_ranges)
        # if all the data_file is after the start time, then mark as testing data
        testing = False
        if data_file[0, 0] >= tot_start_time:
            testing = True

        input_features = []
        output_features = []

        ### Step 1: find the first data sync or background sync for each file, cut the file access patterns to that point
        
        # sort the data_file by time
        data_file = data_file[data_file[:, 0].argsort()]

        # find the first flush after the first access of the data file
        first_access = data_file[0, 0]
        first_flush = (int(first_access) // data_flush_period) * data_flush_period + data_flush_period

        if first_flush - first_access < data_delay_to_next_sync_threshold:
            first_flush = first_flush + data_flush_period

        # cut the data_file to the first flush
        page_cache_accesses = data_file[data_file[:, 0] < first_flush]

        ### Step 2: calculate the input features for each file
        # F1/2: Average read/write iops, read -> read and pread64, write -> write and pwrite64, only sum at index 3

        all_reads = page_cache_accesses[np.isin(page_cache_accesses[:, 1], [str2index(key_ops,"read"), str2index(key_ops,"pread64")])]

        all_writes = page_cache_accesses[np.isin(page_cache_accesses[:, 1], [str2index(key_ops,"write"), str2index(key_ops, "pwrite64")])]

        input_features.append((np.sum(all_reads[:, 3])) / (first_flush - first_access))

        input_features.append((np.sum(all_writes[:, 3])) / (first_flush - first_access))

        # F3/4: Average read/write size
        if len(all_reads) == 0:
            input_features.append(0)
        else:
            input_features.append(np.mean(all_reads[:, 3]))

        if len(all_writes) == 0:
            input_features.append(0)
        else:
            input_features.append(np.mean(all_writes[:, 3]))

        # F5: calculate entrophy of the 4th column

        unique, counts = np.unique(page_cache_accesses[:, 4] // block_size, return_counts=True)
        # input_features.append(scipy.stats.entropy(page_cache_accesses[:, 4] // block_size))
        probabilities = counts / np.sum(counts)
        input_features.append(-np.sum(probabilities * np.log(probabilities)))
        total_numlpas += np.sum(counts)
        total_numfiles += 1

        original_entrophys.append(-np.sum(probabilities * np.log(probabilities)))
        
        sample_pool = page_cache_accesses[:, 4] // block_size
        # sample the page_cache_accesses[:, 4] // block_size into at most 100 lpas
        if len(sample_pool) > 100:
            sample_pool = np.random.choice(sample_pool, 100, replace=False)
        unique, counts = np.unique(sample_pool, return_counts=True)
        probabilities = counts / np.sum(counts)
        sampled_entrophys.append(-np.sum(probabilities * np.log(probabilities)))

        # F6: rw ratio
        if len(all_writes) == 0:
            input_features.append(1)
        elif len(all_reads) == 0:
            input_features.append(0)
        else:
            input_features.append(np.sum(all_reads[:, 3]) / np.sum(all_writes[:, 3]))

        # F7: maximum concurrent accesses
        # TODO we need to parse again to get the maximum concurrent accesses
        # the number of unique values at page_cache_accesses[:, 5]
        input_features.append(len(np.unique(page_cache_accesses[:, 5])))

        # F8: average open time
        # the average time between open and close, if in the initial access, theere is no close, then count until the initial flush

        all_open = page_cache_accesses[page_cache_accesses[:, 1] == str2index(key_ops,"openat")]

        all_close = page_cache_accesses[page_cache_accesses[:, 1] == str2index(key_ops,"close")]

        sum_timestamp_open = all_open[:, 0].sum()

        sum_timestamp_close = all_close[:, 0].sum()

        if len(all_open) > len(all_close):
            sum_timestamp_close += first_flush * (len(all_open) - len(all_close))
            if len(all_open) == 0:
                input_features.append(sum_timestamp_close - sum_timestamp_open)
            else:
                input_features.append((sum_timestamp_close - sum_timestamp_open) / len(all_open))
        else:
            sum_timestamp_open += first_flush * (len(all_close) - len(all_open))
            if len(all_close) == 0:
                input_features.append(sum_timestamp_close - sum_timestamp_open)
            else:
                input_features.append((sum_timestamp_close - sum_timestamp_open) / len(all_close))
        
        # F9: readahead size

        all_readahead = page_cache_accesses[page_cache_accesses[:, 1] == str2index(key_ops,"readahead")]

        input_features.append(np.sum(all_readahead[:, 3]))

        # F10: fallocate size

        all_fallocate = page_cache_accesses[page_cache_accesses[:, 1] == str2index(key_ops,"fallocate")]

        input_features.append(np.sum(all_fallocate[:, 3]))

        # F11: fadvise flags

        all_fadvise = page_cache_accesses[page_cache_accesses[:, 1] == str2index(key_ops,"fadvise64")]
        if len(all_fadvise) == 0:
            input_features.append(0)
        else:
            input_features.append(np.mean(all_fadvise[:, 3]))

        # F12: open_flags
        if len(all_open) == 0:
            input_features.append(0)
        else:
            input_features.append(np.mean(all_open[:, 3]))

        # F13: fsync requency

        all_fsync = page_cache_accesses[page_cache_accesses[:, 1] == str2index(key_ops,"fsync")]

        input_features.append(len(all_fsync))

        # F14: fstat frequency

        all_fstat = page_cache_accesses[page_cache_accesses[:, 1] == str2index(key_ops,"fstat")]

        input_features.append(len(all_fstat))

        # OF1: average storage bandwidth in the entire file open time
        if len(blk_reqs) == 0:
            output_features.append(0)
        else:
            all_rw_total = blk_reqs[(blk_reqs[:, 1] == str2index(key_ops,"read")) | (blk_reqs[:, 1] == str2index(key_ops,"write"))]

            if len(all_rw_total) == 0:
                output_features.append(0)
            else:
                if all_rw_total[-1, 0] - all_rw_total[0, 0] == 0:
                    output_features.append(np.sum(all_rw_total[:, 2]))
                else:
                    output_features.append(np.sum(all_rw_total[:, 2]) / (all_rw_total[-1, 0] - all_rw_total[0, 0]))
        

        # OF2/3: overwrite ratio and file size
        unlinks = data_file[data_file[:, 1] == str2index(key_ops,"unlink")]
        if len(unlinks) != 0:
            output_features.append(1)
        else:
            all_write_total = data_file[(data_file[:, 1] == str2index(key_ops,"write")) | (data_file[:, 1] == str2index(key_ops,"pwrite64"))]
            all_read_total = data_file[(data_file[:, 1] == str2index(key_ops,"read")) | (data_file[:, 1] == str2index(key_ops,"pread64"))]
            tree = IntervalTree()
            overlap_write = 0
            write = 0
            size = 0
            for i in range(len(all_write_total)):
                if all_write_total[i, 4] == 0:
                    continue
                interv = [all_write_total[i, 2], all_write_total[i, 2] + all_write_total[i, 4]]
                write += interv[1] - interv[0]
                if interv[1] > size:
                    size = interv[1]
                env = tree.overlap(interv[0], interv[1])
                for iv in env:
                    e = iv.end
                    b = iv.begin
                    overlap_write += b - e
                tree.addi(interv[0], interv[1])

            if len(all_read_total) != 0:
                max_read_lpa = all_read_total[np.argmax(all_read_total[:, 2])]

                if max_read_lpa[2] + max_read_lpa[4] > size:
                    size = max_read_lpa[2] + max_read_lpa[4]

            # calculate the itotal size of the intervals
            iv_size = 0
            for iv in tree:
                iv_size += iv.end - iv.begin

            overlap_write = write - iv_size


            if overlap_write == 0 or write == 0:
                output_features.append(0)
            else:
                output_features.append(overlap_write / write)
        
        # size is the maximum lpa in the data_file
        all_acc = data_file[(data_file[:, 1] == str2index(key_ops,"write")) | (data_file[:, 1] == str2index(key_ops,"pwrite64")) | (data_file[:, 1] == str2index(key_ops,"read")) | (data_file[:, 1] == str2index(key_ops,"pread64"))]
        if len(all_acc) != 0:
            size = np.max(all_acc[:, 2] + all_acc[:, 4])
        else:
            size = 0
        # total_storage_footprint += size
        output_features.append(size)

        if file_fullname.endswith(".log"):
            output_features.append(0)
        else:
            output_features.append(1)

        # finally, we get the start and end time of the access to a file
        # start time is the first access time
        start_time = data_file[0, 0]
        # end time is the last access time
        end_time = data_file[-1, 0]
        all_file_lifetimes.append([start_time, end_time])

        # aggregate the features
        all_input_features.append(input_features)
        all_output_features.append(output_features)

        if testing:
            testing_input_features.append(input_features)
            testing_output_features.append(output_features)
            testing_file_lifetimes.append([start_time, end_time])

    return all_input_features, all_output_features, all_file_lifetimes, testing_input_features, testing_output_features, testing_file_lifetimes, total_io_traffic, total_storage_footprint, total_numlpas, total_numfiles, original_entrophys, sampled_entrophys


def parse_ml_features(mapping_numpy_file, syscalls_file, mapping_blk_files, blk_files, out_folder, numthreads=1):
    f = open(mapping_numpy_file, "r")
    mapping_numpy_file = json.load(f)
    syscalls_per_file = np.load(syscalls_file, allow_pickle=True)
    syscalls_per_file = syscalls_per_file[()]

    f = open(mapping_blk_files, "r")
    mapping_blk_files = json.load(f)
    blk_files = np.load(blk_files, allow_pickle=True)
    blk_files = blk_files.item()

    with open("syscall_filter.json", "r") as f:
        syscall_filter = json.load(f)
    
    all_files = list(mapping_numpy_file.keys())

    # create file ranges based on numthreads and len of all_files
    file_ranges = []
    num_files = len(all_files)
    num_files_per_thread = num_files // numthreads
    for i in range(numthreads):
        start = i * num_files_per_thread
        end = start + num_files_per_thread
        if end > num_files:
            end = num_files
        file_ranges.append([start, end])
        
    os.environ["RAY_DEDUP_LOGS"] = "0"
    ray.init()
    
    # create shared objects
    shared_files_ref = ray.put(mapping_numpy_file)
    assert isinstance(shared_files_ref, ray.ObjectRef), "shared_files_ref is not an ObjectRef"

    shared_data_ref = ray.put(syscalls_per_file)
    assert isinstance(shared_data_ref, ray.ObjectRef), "shared_data_ref is not an ObjectRef"

    shared_blk_mapping_ref = ray.put(mapping_blk_files)
    assert isinstance(shared_blk_mapping_ref, ray.ObjectRef), "shared_blk_mapping_ref is not an ObjectRef"

    shared_blk_files_ref = ray.put(blk_files)
    assert isinstance(shared_blk_files_ref, ray.ObjectRef), "shared_blk_files_ref is not an ObjectRef"
    
    shared_op_ref = ray.put(syscall_filter["key_ops"])
    assert isinstance(shared_op_ref, ray.ObjectRef), "shared_op_ref is not an ObjectRef"

    # get the starting time and end time of the workload
    start_time = 1000000000
    end_time = 0
    # sort the file accesses by time
    for file in syscalls_per_file:
        # sort first
        syscalls_per_file[file] = syscalls_per_file[file][syscalls_per_file[file][:, 0].argsort()]
        if syscalls_per_file[file][0, 0] < start_time:
            start_time = syscalls_per_file[file][0, 0]
        if syscalls_per_file[file][-1, 0] > end_time:
            end_time = syscalls_per_file[file][-1, 0]
    # divide the time into 5 minutes intervals
    time_intervals = []
    for i in range(int(start_time), int(end_time), 5 * 60):
        time_intervals.append([i, i + 5 * 60])
    for i, intervals in enumerate(time_intervals):
        print(f"Time interval {i}: {intervals}")
    
    print("Total files: ", len(all_files)) 
    

    # create tasks
    # tasks = [parse_ml_features_for_files.remote(shared_files_ref, shared_data_ref, shared_op_ref, file_range) for file_range in file_ranges]
    tasks = [parse_ml_features_for_files.remote(thread_id, shared_files_ref, shared_data_ref, shared_blk_mapping_ref, shared_blk_files_ref, shared_op_ref, file_range, start_time, end_time) for thread_id, file_range in enumerate(file_ranges)]

    # TODO concatenate all the results
    total_input_features = []
    total_output_features = []
    total_file_lifetimes = []
    testing_file_lifetimes = []
    testing_input_features = []
    testing_output_features = []
    storage_traffic = 0
    storage_footprint = 0
    tt_files = 0
    tt_lpas = 0
    all_entrophys = []
    all_sampled_entrophys = []
    for i, task in enumerate(tasks):
        input_features, output_features, file_lifetime, testing_input_features, testing_output_features, testing_file_lifetimes, total_io_traffic, total_storage_footprint, total_numlpas, total_numfiles, original_entrophys, sampled_entrophys  = ray.get(task)
        storage_traffic += total_io_traffic
        storage_footprint += total_storage_footprint
        total_input_features += input_features
        total_output_features += output_features
        total_file_lifetimes += file_lifetime
        testing_input_features += testing_input_features
        testing_output_features += testing_output_features
        testing_file_lifetimes += testing_file_lifetimes
        tt_files += total_numfiles
        tt_lpas += total_numlpas
        all_entrophys += original_entrophys
        all_sampled_entrophys += sampled_entrophys
        print(f"Processed {i} / {len(tasks)}", end="\r")

    # shutdown ray
    ray.shutdown()

    print(f"Total input features: {len(total_input_features)}")

    print(f"Total storage traffic: {storage_traffic}")
    print(f"Total storage footprint: {storage_footprint}")

    print(f"Average LPA for each file: {tt_lpas / tt_files}")

    print(f"Average original entrophy: {np.mean(all_entrophys)}")
    print(f"Average sampled entrophy: {np.mean(all_sampled_entrophys)}")

    # save the results
    np.save(f"{out_folder}/training_input_features.npy", total_input_features)
    np.save(f"{out_folder}/training_output_features.npy", total_output_features)
    # np.save(f"{out_folder}/file_lifetimes.npy", total_file_lifetimes)
    # np.save(f"{out_folder}/testing_input_features.npy", testing_input_features)
    # np.save(f"{out_folder}/testing_output_features.npy", testing_output_features)
    # np.save(f"{out_folder}/testing_file_lifetimes.npy", testing_file_lifetimes)

    print(f"Saved input features to {out_folder}/input_features.npy")

    # for idx, interval in enumerate(time_intervals):
    #     ray.init()

    #     # create shared objects
    #     shared_files_ref = ray.put(mapping_numpy_file)
    #     assert isinstance(shared_files_ref, ray.ObjectRef), "shared_files_ref is not an ObjectRef"

    #     shared_data_ref = ray.put(syscalls_per_file)
    #     assert isinstance(shared_data_ref, ray.ObjectRef), "shared_data_ref is not an ObjectRef"

    #     shared_blk_mapping_ref = ray.put(mapping_blk_files)
    #     assert isinstance(shared_blk_mapping_ref, ray.ObjectRef), "shared_blk_mapping_ref is not an ObjectRef"

    #     shared_blk_files_ref = ray.put(blk_files)
    #     assert isinstance(shared_blk_files_ref, ray.ObjectRef), "shared_blk_files_ref is not an ObjectRef"

    #     shared_op_ref = ray.put(syscall_filter["key_ops"])
    #     assert isinstance(shared_op_ref, ray.ObjectRef), "shared_op_ref is not an ObjectRef"
        
    #     tasks = [parse_ml_features_for_files.remote(thread_id, shared_files_ref, shared_data_ref, shared_blk_mapping_ref, shared_blk_files_ref, shared_op_ref, file_range, interval[0], interval[1]) for thread_id, file_range in enumerate(file_ranges)]

    #     total_input_features = []
    #     total_output_features = []
    #     total_file_lifetimes = []
    #     testing_file_lifetimes = []
    #     testing_input_features = []
    #     testing_output_features = []

    #     for j, task in enumerate(tasks):
    #         input_features, output_features, file_lifetime, testing_input_features, testing_output_features, testing_file_lifetimes, total_io_traffic, total_storage_footprint = ray.get(task)
    #         total_input_features += input_features
    #         total_output_features += output_features
    #         total_file_lifetimes += file_lifetime
    #         testing_input_features += testing_input_features
    #         testing_output_features += testing_output_features
    #         testing_file_lifetimes += testing_file_lifetimes
    #         print(f"Processed {j} / {len(tasks)}", end="\r")
        
    #     # shutdown ray
    #     ray.shutdown()

    #     # save the results
    #     np.save(f"{out_folder}/intermediate/{idx}_training_input_features.npy", total_input_features)
    #     np.save(f"{out_folder}/intermediate/{idx}_training_output_features.npy", total_output_features)
    #     # np.save(f"{out_folder}/intermediate/file_lifetimes_{idx}.npy", total_file_lifetimes)
    #     np.save(f"{out_folder}/intermediate/{idx}_testing_input_features.npy", testing_input_features)
    #     np.save(f"{out_folder}/intermediate/{idx}_testing_output_features.npy", testing_output_features)
    #     # np.save(f"{out_folder}/intermediate/testing_file_lifetimes_{idx}.npy", testing_file_lifetimes)

        


    