import os
import ray
import datetime as dt
import pandas as pd
import numpy as np
import json
import hashlib
import xxhash

# xxhash.xxh64(b"hello").intdigest()  # always a positive integer

def consistent_hash(s: str) -> str:
    return hashlib.sha256(s.encode()).hexdigest()

MAX_SYSCALL_NUMBER_PER_PROCESS = 1*10**7  ## 10,000,000
MAX_SYSCALL_NUMBER = 1*10**9   ## 1,000,000,000
NUM_FEATURES = 7

with open("syscall_filter.json", "r") as f:
    syscall_filter = json.load(f)

key_ops = syscall_filter["key_ops"]
skip_ops = syscall_filter["skip_ops"]
linux_open_flags = syscall_filter["linux_open_flags"]
linux_fadvise_flags = syscall_filter["linux_fadvise_flags"]
linux_fallocate_flags = syscall_filter["linux_fallocate_flags"]

# define the format of *.file,
# read/write: [time, op, fname_id, size, offset]
# open: [time, op, filename_id, flags, -1]
# close/fstat/fsync: [time, op, filename_id, -1, -1]
# lseek: [time, op, filename_id, offset, -1]
# fadvise64: [time, op, filename_id, flags, -1]
# fallocate: [time, op, filename_id, offset, len]

def positive_hash(s):
    return xxhash.xxh64(s.encode()).intdigest()  & 0x7fffffff

@ray.remote
def parse_strace_file(input_file):
    print("Parsing strace file: ", input_file)
    
    with open(input_file, "r") as f:
        pid = input_file.split(".")[-1] # get the pid from the strace filename
        parsed_syscalls = np.zeros((MAX_SYSCALL_NUMBER_PER_PROCESS, NUM_FEATURES))
        seekptr_table = {}
        syscall_count = 0
        fd_table = {}   # fd -> hash(filename)
        hashed_fname_table = {} # hash(filename) -> filename 
        for i, line in enumerate(f):
            if syscall_count >= MAX_SYSCALL_NUMBER_PER_PROCESS:
                print(f"Exceeded maximum number of syscalls: {MAX_SYSCALL_NUMBER_PER_PROCESS}")
                break
            
            if "detached" in line or "exited with" in line:
                continue

            index0, index1 = line.find("("), line.rfind(")")
            first_segment, second_segment, third_segment = line[:index0], line[index0+1:index1], line[index1+1:]

            try:
                time, op = first_segment.split(" ")
                time = time.split(":")
                time = float(time[0]) * 3600 + float(time[1]) * 60 + float(time[2])
            except ValueError:
                continue

            try:
                op_id = key_ops.index(op)
            except ValueError:
                continue
                
            args = second_segment.split(", ")
            ret_args = third_segment.strip().split(" ")
            if len(ret_args) < 2:
                continue
            try:
                retval = int(ret_args[1])
            except ValueError:
                continue
        
            if op == "openat":
                filename = args[1]
                fd = int(retval)
                hashed_filename = positive_hash(filename)
                fd_table[fd] = hashed_filename
                if hashed_filename not in hashed_fname_table:
                    hashed_fname_table[hashed_filename] = filename
                
                seekptr_table[fd] = 0
                all_flags = args[2].split("|")
                if "0" in all_flags:
                    open_flags = 0
                else:
                    open_flags = sum([2**linux_open_flags.index(flag) for flag in all_flags])
                syscall = [time, op_id, hashed_filename, open_flags, -1, pid, -1]
                parsed_syscalls[syscall_count] = syscall
                syscall_count += 1

            # TODO this is a bug!!!!!
            elif op == "close":
                fd = int(args[0])
                if fd in fd_table:   
                    del fd_table[fd]
            
            elif op in ["read", "write", "pread64", "pwrite64", "lseek", "fadvise64", "fstat", "fsync", "fallocate", "fallocate", "readahead"]:
                fd = int(args[0])
                if fd not in fd_table:
                    # creating a temporary file name
                    filename = "tmp_file_" + str(input_file.split(".")[-1]) + "_" +  str(fd) + "_" + str(time)
                    hashed_filename = positive_hash(filename)
                    fd_table[fd] = hashed_filename
                    seekptr_table[fd] = 0
                    if hashed_filename not in hashed_fname_table:
                        hashed_fname_table[hashed_filename] = filename
                
                hashed_filename = fd_table[fd]
                
                if op == "read" or op == "write":
                    syscall = [time, op_id, hashed_filename, int(args[-1]), seekptr_table[int(args[0])], pid, -1]
                    seekptr_table[int(args[0])] += int(args[-1]) 
                
                elif op == "pread64" or op == "pwrite64":
                    syscall = [time, op_id, hashed_filename, int(args[-2]), int(args[-1]), pid, -1]
                    seekptr_table[int(args[0])] += int(args[-1])
                
                elif op == "lseek":
                    seekptr_table[int(args[0])] = int(retval)
                    syscall = [time, op_id, hashed_filename, int(args[1]), -1, pid, -1]
            
                elif op == "fadvise64":
                    all_flags = args[1].split("|")
                    if "0" in all_flags:
                        flags = 0
                    else:
                        flags = sum([2**linux_fadvise_flags.index(flag) for flag in args[1].split("|")])
                    syscall = [time, op_id, hashed_filename, flags, -1, pid, -1]
            
                elif op == "fstat" or op == "fsync":
                    syscall = [time, op_id, hashed_filename, -1, -1, pid, -1]
            
                elif op == "fallocate":
                    syscall = [time, op_id, hashed_filename, int(args[2]), int(args[3]), pid, -1]
                
                elif op == "readahead":
                    syscall = [time, op_id, fd_table[int(args[0])], int(args[2]), int(args[1]), pid, -1]
                    parsed_syscalls[syscall_count] = syscall
                    syscall_count += 1
                # this is a BUG!!!!!
                elif op == "fallocate":
                    all_flags = args[1].split("|")
                    if "0" in all_flags:
                        flags = 0
                    else:
                        flags = sum([2**linux_fallocate_flags.index(flag) for flag  in args[1].split("|")])
                    syscall = [time, op_id, fd_table[int(args[0])], int(args[2]),   int(args[3]), pid, flags]
                    parsed_syscalls[syscall_count] = syscall
                    syscall_count += 1

                parsed_syscalls[syscall_count] = syscall
                syscall_count += 1
                
                # end of read/write/pread64/pwrite64/lseek/fadvise64/fstat/fsync/fallocate
            elif op == "unlink":
                filename = args[0]
                hashed_filename = positive_hash(filename)
                if hashed_filename not in hashed_fname_table:
                    hashed_fname_table[hashed_filename] = filename
                
                
                syscall = [time, op_id, hashed_filename, -1, -1, pid, -1]
            
                parsed_syscalls[syscall_count] = syscall
                syscall_count += 1
            
            elif op in skip_ops:
                continue
                
    print(f"Finished parsing strace file: {input_file} at {dt.datetime.now()} with {syscall_count} syscalls")
    
    # convert the parsed_syscalls to numpy array

    return parsed_syscalls[:syscall_count], hashed_fname_table, input_file

@ray.remote
def parse_strace_file_coalesce(input_file, read_coalesce=16384*16, write_coalesce=16384*4):
    print("Parsing strace file: ", input_file)
    # First, we parse everything
    with open(input_file, "r") as f:
        pid = input_file.split(".")[-1] # get the pid from the strace filename
        parsed_syscalls = np.zeros((MAX_SYSCALL_NUMBER_PER_PROCESS, NUM_FEATURES))
        seekptr_table = {}
        syscall_count = 0
        fd_table = {}   # fd -> hash(filename)
        hashed_fname_table = {} # hash(filename) -> filename 
        for i, line in enumerate(f):
            if syscall_count >= MAX_SYSCALL_NUMBER_PER_PROCESS:
                print(f"Exceeded maximum number of syscalls: {MAX_SYSCALL_NUMBER_PER_PROCESS}")
                break
            
            if "detached" in line or "exited with" in line:
                continue

            index0, index1 = line.find("("), line.rfind(")")
            first_segment, second_segment, third_segment = line[:index0], line[index0+1:index1], line[index1+1:]

            try:
                time, op = first_segment.split(" ")
                time = time.split(":")
                time = float(time[0]) * 3600 + float(time[1]) * 60 + float(time[2])
            except ValueError:
                continue

            try:
                op_id = key_ops.index(op)
            except ValueError:
                continue
                
            args = second_segment.split(", ")
            ret_args = third_segment.strip().split(" ")
            if len(ret_args) < 2:
                continue
            try:
                retval = int(ret_args[1])
            except ValueError:
                continue
        
            if op == "openat":
                filename = args[1]
                fd = int(retval)
                hashed_filename = positive_hash(filename)
                fd_table[fd] = hashed_filename
                if hashed_filename not in hashed_fname_table:
                    hashed_fname_table[hashed_filename] = filename
                
                
                seekptr_table[fd] = 0
                all_flags = args[2].split("|")
                if "0" in all_flags:
                    open_flags = 0
                else:
                    open_flags = sum([2**linux_open_flags.index(flag) for flag in all_flags])
                syscall = [time, op_id, hashed_filename, open_flags, -1, pid, -1]
                parsed_syscalls[syscall_count] = syscall
                syscall_count += 1

            # TODO this is a bug!!!!!
            elif op == "close":
                fd = int(args[0])
                if fd in fd_table:   
                    del fd_table[fd]
            
            elif op in ["read", "write", "pread64", "pwrite64", "lseek", "fadvise64", "fstat", "fsync", "fallocate", "fallocate", "readahead"]:
                fd = int(args[0])
                if fd not in fd_table:
                    # creating a temporary file name
                    filename = "tmp_file_" + str(input_file.split(".")[-1]) + "_" +  str(fd) + "_" + str(time)
                    hashed_filename = positive_hash(filename)
                    fd_table[fd] = hashed_filename
                    seekptr_table[fd] = 0
                    if hashed_filename not in hashed_fname_table:
                        hashed_fname_table[hashed_filename] = filename
                
                hashed_filename = fd_table[fd]
                
                if op == "read" or op == "write":
                    syscall = [time, op_id, hashed_filename, int(args[-1]), seekptr_table[int(args[0])], pid, -1]
                    seekptr_table[int(args[0])] += int(args[-1]) 
                
                elif op == "pread64" or op == "pwrite64":
                    syscall = [time, op_id, hashed_filename, int(args[-2]), int(args[-1]), pid, -1]
                    seekptr_table[int(args[0])] += int(args[-1])

                
                elif op == "lseek":
                    seekptr_table[int(args[0])] = int(retval)
                    syscall = [time, op_id, hashed_filename, int(args[1]), -1, pid, -1]
            
                elif op == "fadvise64":
                    all_flags = args[1].split("|")
                    if "0" in all_flags:
                        flags = 0
                    else:
                        flags = sum([2**linux_fadvise_flags.index(flag) for flag in args[1].split("|")])
                    syscall = [time, op_id, hashed_filename, flags, -1, pid, -1]
            
                elif op == "fstat" or op == "fsync":
                    syscall = [time, op_id, hashed_filename, -1, -1, pid, -1]
            
                elif op == "fallocate":
                    syscall = [time, op_id, hashed_filename, int(args[2]), int(args[3]), pid, -1]
                
                elif op == "readahead":
                    syscall = [time, op_id, fd_table[int(args[0])], int(args[2]), int(args[1]), pid, -1]
                    parsed_syscalls[syscall_count] = syscall
                    syscall_count += 1
                # this is a BUG!!!!!
                elif op == "fallocate":
                    all_flags = args[1].split("|")
                    if "0" in all_flags:
                        flags = 0
                    else:
                        flags = sum([2**linux_fallocate_flags.index(flag) for flag  in args[1].split("|")])
                    syscall = [time, op_id, fd_table[int(args[0])], int(args[2]),   int(args[3]), pid, flags]
                    parsed_syscalls[syscall_count] = syscall
                    syscall_count += 1

                parsed_syscalls[syscall_count] = syscall
                syscall_count += 1
                
                # end of read/write/pread64/pwrite64/lseek/fadvise64/fstat/fsync/fallocate
            elif op == "unlink":
                filename = args[0]
                hashed_filename = positive_hash(filename)
                if hashed_filename not in hashed_fname_table:
                    hashed_fname_table[hashed_filename] = filename
                
                
                syscall = [time, op_id, hashed_filename, -1, -1, pid, -1]
            
                parsed_syscalls[syscall_count] = syscall
                syscall_count += 1
            
            elif op in skip_ops:
                continue
                
    print(f"Finished parsing strace file: {input_file} at {dt.datetime.now()} with {syscall_count} syscalls")
    
    key_ops_reverse = {}
    for i, op in enumerate(key_ops):
        key_ops_reverse[op] = i

    # convert the parsed_syscalls to numpy array
    # The, we do the coalescing
    # read/write coalescing
    coalesced_syscalls = []
    coalesced_indexs = set()
    for i in range(syscall_count):
        if i % 10000 == 0:
            print(f"Coalescing syscalls: {i}/{syscall_count}", end="\r")
        if i in coalesced_indexs:
            coalesced_indexs.remove(i)
            continue
        syscall = parsed_syscalls[i]
        if syscall[1] == key_ops_reverse["read"] or syscall[1] == key_ops_reverse["pread64"]:
            for j in range(i+1, min(i + 100, syscall_count)):
                if j in coalesced_indexs:
                    continue
                if parsed_syscalls[j][1] == key_ops_reverse["read"] or parsed_syscalls[j][1] == key_ops_reverse["pread64"]:
                    if parsed_syscalls[j][2] == syscall[2]:
                        syscall[3] += parsed_syscalls[j][3]
                        coalesced_indexs.add(j)
                        if syscall[3] >= read_coalesce:
                            break
            coalesced_syscalls.append(syscall)
        elif syscall[1] == key_ops_reverse["write"] or syscall[1] == key_ops_reverse["pwrite64"]:
            for j in range(i+1, min(i + 100, syscall_count)):
                if j in coalesced_indexs:
                    continue
                if parsed_syscalls[j][1] == key_ops_reverse["write"] or parsed_syscalls[j][1] == key_ops_reverse["pwrite64"]:
                    if parsed_syscalls[j][2] == syscall[2]:
                        if parsed_syscalls[j][4] <= syscall[4] + write_coalesce and parsed_syscalls[j][4] >= syscall[4]:
                            syscall[3] += parsed_syscalls[j][3]
                            coalesced_indexs.add(j)
                            if syscall[3] >= write_coalesce:
                                break
            coalesced_syscalls.append(syscall)
        else:
            coalesced_syscalls.append(syscall)
    
    return np.array(coalesced_syscalls), hashed_fname_table, input_file


def parse_strace(in_folder, out_folder, mode):
    trace_name = os.path.basename(in_folder[0:-1])
    # the input folder should contain the strace files
    files = [f for f in os.listdir(in_folder) if f.startswith("strace")]

    # add time measurement
    start_time = dt.datetime.now()
    print(f"Start time: {start_time}")
    # Initialize Ray on all the cores
    
    os.environ["RAY_DEDUP_LOGS"] = "0"
    ray.init()

    # Parse the strace files
    results = []
    for f in files:
        results.append(parse_strace_file.remote(in_folder + "/" + f))

    # combine the results by filename
    parsed_syscalls = np.zeros((MAX_SYSCALL_NUMBER, NUM_FEATURES))
    total_syscalls = 0
    file_mapping = {}
    for i, result in enumerate(results):
        print(f"Processing result {i+1}/{len(results)}")
        parsed_syscalls_per_process, mapping_per_process, filename = ray.get(result)
        # update syscalls
        num_syscalls = len(parsed_syscalls_per_process)
        parsed_syscalls[total_syscalls:total_syscalls+num_syscalls] = parsed_syscalls_per_process
        total_syscalls += num_syscalls
        # update file_mapping
        file_mapping.update(mapping_per_process)
        
    parsed_syscalls = parsed_syscalls[:total_syscalls] 
    print("Length of parsed_syscalls: ", len(parsed_syscalls))
        
    # Shutdown Ray
    ray.shutdown()
    time_processing = dt.datetime.now()
    print(f"Time elapsed processing: {time_processing - start_time}")

    # Use pandas group_bys to combine the results by filename

    print("Combining the results by filename")
    # stack the results
    pd_syscalls = pd.DataFrame(parsed_syscalls, columns=["time", "op", "filename_id", "len", "offset", "pid", "flags"])

    # print an example output
    print(pd_syscalls.head())

    time_convertpd = dt.datetime.now()
    print(f"Time elapsed combining: {time_convertpd - time_processing}")
    
    # print("Replacing filename_id with integer")
    # pd_syscalls['filename_id'], unique_values = pd.factorize(pd_syscalls['filename_id'])
    
    # time_replace = dt.datetime.now()
    # print(f"Time elapsed replacing: {time_replace - time_convertpd}")

    # save the mapping 
    print("Saving the mapping")
    with open(out_folder + "mapping.json", "w") as f:
        json.dump(file_mapping, f)
    
    # group by filename_id
    print("Grouping the results by filename_id")
    grouped = pd_syscalls.groupby("filename_id")
    # create a dictionary to store the results
    # save the grouped object to an npy file
    npy_data = {}
    print("Saving the grouped results to npy file")
    for name, group in grouped:
        print(f"Processing file: {name} total files {len(grouped)}", end="\r")
        npy_data[name] = group.to_numpy()
    
    time_save_npy0 = dt.datetime.now()
    print(f"Time elapsed saving npy: {time_save_npy0 - time_convertpd}")
    
    # save the npy data
    print("Saving the npy data")
    np.save(out_folder + "data.npy", npy_data, allow_pickle=True)

    time_save_npy = dt.datetime.now()
    print(f"Time elapsed saving npy: {time_save_npy - time_save_npy0}")

    time_total = dt.datetime.now() - start_time
    print(f"Total time elapsed: {time_total}")

def parse_strace_replay(in_folder, out_folder, mode):
    trace_name = os.path.basename(in_folder[0:-1])
    # the input folder should contain the strace files
    files = [f for f in os.listdir(in_folder) if f.startswith("strace")]

    # add time measurement
    start_time = dt.datetime.now()
    print(f"Start time: {start_time}")
    # Initialize Ray on all the cores
    
    os.environ["RAY_DEDUP_LOGS"] = "0"
    ray.init()

    # Parse the strace files
    results = []
    for f in files:
        # parse_strace_file_coalesce(input_file, read_coalesce=16384*16, write_coalesce=16384*4)
        if "ycsb" in in_folder:
            results.append(parse_strace_file_coalesce.remote(in_folder + "/" + f, 16384*16, 16384*4))
        else:
            results.append(parse_strace_file_coalesce.remote(in_folder + "/" + f, 16384, 16384*4))

    # separately store each file, so when we replay, we can use the same file name
    file_mapping = {}
    filename2data = {}
    for i, result in enumerate(results):
        print(f"Processing result {i+1}/{len(results)}")
        parsed_syscalls_per_process, mapping_per_process, filename = ray.get(result)
        filename_parsed = filename.split("/")[-1] + ".parsed"
        filename2data[filename_parsed] = parsed_syscalls_per_process
        # update file_mapping
        file_mapping.update(mapping_per_process)
    
    # parsed_syscalls = parsed_syscalls[:total_syscalls] 
    # print("Length of parsed_syscalls: ", len(parsed_syscalls))
    
    # Shutdown Ray
    ray.shutdown()
    time_processing = dt.datetime.now()
    print(f"Time elapsed processing: {time_processing - start_time}")

    # separately store the files and the file mapping
    print("Saving the mapping")
    mapping_filename = os.path.join(out_folder, "mapping.json")
    with open(mapping_filename, "w") as f:
        json.dump(file_mapping, f)
    
    # save the parsed syscalls
    print("Saving the parsed syscalls")
    for filename, data in filename2data.items():
        np.save(os.path.join(out_folder, filename), data)
    
    
