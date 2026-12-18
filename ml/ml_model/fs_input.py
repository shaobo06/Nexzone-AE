import os
import ray
import datetime as dt
import pandas as pd
import numpy as np
import json
import torch
from torch import nn
from torch.utils.data import DataLoader, Dataset
from torchvision import datasets, transforms
from torchvision.transforms import ToTensor
import bisect
from imblearn.over_sampling import RandomOverSampler, SMOTE, ADASYN
from sklearn.ensemble import RandomForestClassifier, RandomForestRegressor
from sklearn.ensemble import GradientBoostingRegressor
from joblib import dump, load
import pickle
from typing import List, Dict, Tuple, Optional
import random
from intervaltree import Interval, IntervalTree

def visualize(arr):
    hist, bin_edges = np.histogram(arr, bins=10)

    # Print distribution
    for i in range(len(hist)):
        print(f"Range {bin_edges[i]:.2f} - {bin_edges[i+1]:.2f}: {hist[i]} occurrences")

def get_ground_truth(npy_dir, out_file):
    "get the ground truth for the parsed npy files"
    # for isolation, the ground truth is the workload type
    # for overwrite ratio, the ground truth is the overwrite ratio of each file in the workload
    # for bandwidth, the ground truth is the sum of the maximum iosize in all threads, based on the value range, we divide it into 5 classes
    # for file size, the ground truth is the sum of all wirtes in all threads.

    print(f"Getting ground truth for {npy_dir} ...")

    all_files = os.listdir(npy_dir)
    all_files = [f for f in all_files if f.endswith(".npy")]
    
    print(f"Found {len(all_files)} files in {npy_dir}, Data Concatenation ...")
    
    all_data = None
    for file in all_files:
        if file == "data.npy":
            continue
        file_path = os.path.join(npy_dir, file)
        data = np.load(file_path, allow_pickle=True)
        # concat the data to all_data
        if all_data is None:
            if data.shape[0] == 0:
                continue
            all_data = data
        else:
            if data.shape[0] == 0:
                continue
            print(f"Concatenating {file} ...")
            all_data = np.concatenate((all_data, data), axis=0)
    
    print(f"Finished concatenating data, {all_data.shape[0]} records in total.")

    # get the ground truth for each file
    ground_truth_for_files = []
    
    # step 1, group the all_data by files
    all_data = pd.DataFrame(all_data)
    
    all_data.columns = ["time", "op", "filename_id", "size", "seekptr", "pid", "other"]

    groupbyed_data = all_data.groupby("filename_id")

    # step 2, get the ground truth for each file
    print(f"Getting ground truth for each file ...")
    prog = 0
    total = len(groupbyed_data)
    for filename_id, group in groupbyed_data:
        prog += 1
        print(f"\rProcessing {prog}/{total} files ...", end="\r")
        if group.shape[0] == 0:
            ground_truth_for_files.append([filename_id, -1, -1, -1, -1])
            continue
        # overwrite ratio
        ow = 0
        unlinks = group[group["op"] == 11]
        if unlinks.shape[0] > 0:
            ow = 1
        elif "ycsb" not in npy_dir:
            writes = group[group["op"] == 1]
            tree = IntervalTree()
            overlap_write = 0
            write = 0
            size = 0
            for index, row in writes.iterrows():
                # check if the write overlaps with any previous write
                start = row["seekptr"]
                end = row["seekptr"] + row["size"]
                interval = Interval(start, end)
                overlap = tree.overlap(interval)
                if len(overlap) > 0:
                    overlap_write += 1
                    write += 1
                else:
                    write += 1
                    size += row["size"]
                tree.add(interval)
            if write > 0:
                ow = overlap_write / write
            # ow = overlap_write / write
        
        #TODO: get others
        ground_truth_for_files.append([filename_id, ow, -1, -1, -1])

    # visualize the distribution of ow
    visualize([x[1] for x in ground_truth_for_files])
    # step 3, save the ground truth to a file
    print(f"Saving ground truth to {out_file} ...")
    grond_truth = np.array(ground_truth_for_files)
    # save the ground truth to a file
    np.save(out_file, grond_truth)

# 
def get_prediction_result_pretrain(npy_dir, pretrain_model_dir):
    pass

# raw means raw prediction model, shift means the prediction model is shifted from another workload
def get_prediction_result_finetune(npy_dir, fine_tune_model_dir, model_type="raw", shifted_model_dir=None):
    pass




