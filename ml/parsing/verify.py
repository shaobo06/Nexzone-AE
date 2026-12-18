import numpy as np
import pandas as pd
import ray
import json
import scipy
import os

def verify_one_parsed_ml_files(output_folder):
    # read the strace file

    syscalls_per_file = np.load(output_folder + "/data.npy", allow_pickle=True)
    syscalls_per_file = syscalls_per_file[()]

    mapping_numpy_file = json.load(open(output_folder + "/mapping.json", "r"))  
    all_files = list(mapping_numpy_file.keys())

    ml_files_in = np.load(output_folder + "/input_features.npy", allow_pickle=True)

    ml_files_out = np.load(output_folder + "/output_features.npy", allow_pickle=True)

    syscall_filters = json.load(open("syscall_filter.json", "r"))

    key_ops = syscall_filters["key_ops"]

    # random select 10 files and show its syscall trace and in out features
    
    # print number of files
    print(f"Number of files: {len(all_files)}")
    print(f"Number of files in input features: {len(ml_files_in)}")

    print(f"{list(syscalls_per_file.keys())[:10]}")

    tmp_file_cnt = 0
    sst_file_cnt = 0
    log_file_cnt = 0

    for file_name in all_files:
        if "tmp" in mapping_numpy_file[file_name]:
            tmp_file_cnt += 1
        if "sst" in mapping_numpy_file[file_name]:
            sst_file_cnt += 1
        if "log" in mapping_numpy_file[file_name]:
            log_file_cnt += 1
    
    print(f"Number of tmp files: {tmp_file_cnt}")
    print(f"Number of sst files: {sst_file_cnt}")
    print(f"Number of log files: {log_file_cnt}")

    for i in range(10):
        str_file_name = ""
        while "sst" not in str_file_name:
            idx = np.random.randint(0, len(all_files))
            file_name = all_files[idx]
            str_file_name = mapping_numpy_file[file_name]

        print(f"File name: {file_name} {str_file_name}")
        # print(f"Syscall trace: {syscalls_per_file[float(file_name)]}")
        # print("Syscall trace:")
        # for syscall in syscalls_per_file[float(file_name)]:
        #     print(f"{key_ops[int(syscall[1])]} {syscall}")
        print(f"Input features: {ml_files_in[idx]}")
        print(f"Output features: {ml_files_out[idx]}")
        print("\n")




    

    

