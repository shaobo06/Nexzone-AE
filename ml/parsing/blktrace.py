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

def positive_hash(s):
    return xxhash.xxh64(s.encode()).intdigest() % (2**31 - 1)

cmd2op = {
    "OPEN" : "openat",
    "READ" : "read",
    "WRITE" : "write",
}
# TODO debug on the tracing framework
offset = 1

def parse_blktrace(input_file, out_folder):
    if "tpc" in input_file:
        offset = 1
    else:
        offset = 0
    with open(input_file, "r") as f:
        # the format is [fileid, timestamp, operation, size]
        results = {}
        fd2fid = {}
        mapping = {}
        for i, line in enumerate(f):
            print(f"Parsing blktrace {i} ...", end="\r")
            # print(line)
            line = line.strip().split()
            timestr = line[2]
            cmd = line[7 - offset]
            time = float(timestr.split(":")[0]) * 3600 + float(timestr.split(":")[1]) * 60 + float(timestr.split(":")[2])
            if cmd == "BIO":
                if len(line) != 11:
                    continue
                # we should debug the tracing framework
                if line[8 - offset] == "WRITE_TEST" or line[9 - offset] == "NONE":
                    continue
                op = cmd2op[line[9 - offset]]
            else:
                if cmd not in cmd2op:
                    continue
                op = cmd2op[cmd]
            if op not in key_ops:
                continue
            if op == "openat":
                fd = int(line[9 - offset])
                filename = line[8 - offset]
                fid = positive_hash(filename)
                fd2fid[fd] = fid
                mapping[fid] = filename
                size = 0
            elif op == "read" or op == "write":
                fd = int(line[8 - offset])
                if fd not in fd2fid:
                    filename_tmp = f"tmp-{timestr}-{fd}"
                    fid = positive_hash(filename_tmp)
                    fd2fid[fd] = fid
                    mapping[fid] = filename_tmp
                    # continue
                fid = fd2fid[fd]
                size = int(line[10 - offset])
            if fid not in results:
                results[fid] = []
            results[fid].append([time, key_ops.index(op), size])
        # store the results
        time_save_npy0 = dt.datetime.now()
        print(f"Saving blktrace files ...")
        np.save(out_folder + "blk_data.npy", results, allow_pickle=True)
        time_save_npy1 = dt.datetime.now()
        print(f"Finished saving in {time_save_npy1 - time_save_npy0} seconds.")
        print(f"saving the mapopings ...")
        with open(out_folder + "blk_mapping.json", "w") as f:
            f.write(json.dumps(mapping))
        print(f"Finished saving in {dt.datetime.now() - time_save_npy1} seconds.")
