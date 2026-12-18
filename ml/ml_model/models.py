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

# Set seed value
seed_value = 42

# Set seed for Python's random module
random.seed(seed_value)

# Set seed for NumPy's random module
np.random.seed(seed_value)

def positive_hash(s):
    return hash(s) & 0x7fffffff

with open("./parsing/syscall_filter.json", "r") as f:
    syscall_filter = json.load(f)

key_ops = syscall_filter["key_ops"]
skip_ops = syscall_filter["skip_ops"]
linux_open_flags = syscall_filter["linux_open_flags"]
linux_fadvise_flags = syscall_filter["linux_fadvise_flags"]
linux_fallocate_flags = syscall_filter["linux_fallocate_flags"]

# define the dataset structure of the input and output features
class FileStatDataset(Dataset):
    def __init__(self, input_features, output_features):
        self.input_features = np.array(input_features, dtype=np.float32)
        self.output_features = np.array(output_features, dtype=np.float32)
        assert(len(self.input_features) == len(self.output_features))
    def __len__(self):
        return len(self.input_features)
    def __getitem__(self, idx):
        return np.array([self.input_features[idx]]), np.array(self.output_features[idx], dtype=np.float32)

# define the training hyperparameters 
learning_rate = 1e-9
batch_size = 64
epochs = 10

# define the neural network
class NeuralNetwork(nn.Module):
    def __init__(self, input_dim, output_dim):
        super().__init__()
        self.flatten = nn.Flatten()
        self.linear_relu_stack = nn.Sequential(
            nn.Linear(input_dim, 256),
            nn.BatchNorm1d(256),
            nn.ReLU(),
            nn.Linear(256, 256),
            nn.BatchNorm1d(256),
            nn.ReLU(),
            nn.Linear(256, output_dim)
        )
    def forward(self, x):
        x = self.flatten(x)
        logits = self.linear_relu_stack(x)
        return logits

# device for the model to run on 
device = (
    "cpu"
)

##### training, validation and testing loops ######
# the main difference in mse is the claculation of loss function

######### MSE Loss ##########

def train_loop_mse(dataloader, model, loss_fn, optimizer):
    size = len(dataloader.dataset)
    model.train()
    total_loss = 0.0

    for batch, (X, y) in enumerate(dataloader):
        pred = model(X)
        loss = loss_fn(pred, y)

        loss.backward()
        optimizer.step()
        optimizer.zero_grad()

        total_loss += loss.item()

        if batch % 100 == 0:
            current = batch * len(X)
            print(f"Training loss: {loss.item():>7f} at batch [{current:>5d}/{size}]")

    avg_loss = total_loss / len(dataloader) / 64
    print(f"Average Training Loss: {avg_loss:.6f}")

    return avg_loss



# Validate/testing the model on validation/testing set
def test_loop_mse(dataloader, model, loss_fn, bucketizer):
    model.eval()
    size = len(dataloader.dataset)
    total_loss = 0.0

    correct = 0
    total = 0

    with torch.no_grad():
        for X, y in dataloader:
            pred = model(X)
            total_loss += loss_fn(pred, y).item()
            # count how many samples are in the same bin as predicton
            for i in range(len(pred)):
                tmp_pred = bucketize(pred[i].item(), bucketizer)
                tmp_y = bucketize(y[i].item(), bucketizer)
                if tmp_pred == tmp_y:
                    correct += 1
                total += 1

    avg_loss = total_loss / len(dataloader) / 64
    print(f"Average Test Loss: {avg_loss:.6f}")

    return avg_loss, correct / total


normalizer = [[None, None] for i in range(14)]

def normalize(x, i):
    if not normalizer[i][0]:
        mean = x.mean()
        std = x.std()
        normalizer[i] = [mean, std]

    return (x - normalizer[i][0]) / (normalizer[i][1] + 1e-8)

# exmaple usage:
# final_testing_inputs, final_testing_outputs, ori_training_inputs, ori_training_outputs = generate_ml_input_output_for_target_workload("./nexzns/data/", "tpch")
def generate_ml_input_output_for_target_workload(in_folder, target_workload):
    # we should store the model in in_folder
    all_workloads = os.listdir(in_folder)
    assert(target_workload in all_workloads)
    # get pre-training dataset
    training_inputs = []
    training_outputs = []
    testing_inputs = []
    testing_outputs = []
    # divide the data into training and testing
    training_percentage = 0.8
    for workload in all_workloads:
        if workload == target_workload:
            continue
        # load the data
        data_load_path = os.path.join(in_folder, workload, "training_input_features.npy")
        data_load_path_output = os.path.join(in_folder, workload, "training_output_features.npy")
        inputs = np.load(data_load_path, allow_pickle=True)
        outputs = np.load(data_load_path_output, allow_pickle=True)
        # normalize input
        input_t = np.transpose(inputs)
        for i in range(len(input_t)):
            input_t[i] = normalize(input_t[i], i)
        inputs = np.transpose(input_t)
        # randomly select 80% of the data for training
        if len(inputs) == 0:
            continue
        if len(inputs) < 100:
            training_inputs.extend(inputs)
            training_outputs.extend(outputs)
        else:
            # randomly select 80% of the data for training
            shuffled_indices = np.random.permutation(len(inputs))
            training_size = int(len(inputs) * training_percentage)
            training_indices = shuffled_indices[:training_size]
            testing_indices = shuffled_indices[training_size:]
            training_inputs.extend(inputs[training_indices])
            training_outputs.extend(outputs[training_indices])
            testing_inputs.extend(inputs[testing_indices])
            testing_outputs.extend(outputs[testing_indices])
    # bucketize the outputs
    print("oversampling the outputs")
    # TODO oversample the training data
    transposed_training_outputs = np.transpose(np.array(training_outputs, dtype=np.float32))
    transposed_testing_outputs = np.transpose(np.array(testing_outputs, dtype=np.float32))
    final_testing_inputs = []
    final_testing_outputs = []
    ori_training_inputs = []
    ori_training_outputs = []
    for i in range(4):
        if i == 0:
            transposed_training_outputs[i] = transposed_training_outputs[i] / (1024 * 1024)
            transposed_testing_outputs[i] = transposed_testing_outputs[i] / (1024 * 1024)
        if i == 2:
            transposed_training_outputs[i] = transposed_training_outputs[i] / (1024 * 1024 * 1024)
            transposed_testing_outputs[i] = transposed_testing_outputs[i] / (1024 * 1024 * 1024)
        ori_training_inputs.append(np.array(training_inputs, dtype=np.float32))
        ori_training_outputs.append(np.expand_dims(transposed_training_outputs[i], axis=1))
        final_testing_inputs.append(np.array(testing_inputs, dtype=np.float32))
        final_testing_outputs.append(np.expand_dims(transposed_testing_outputs[i], axis=1))
    return final_testing_inputs, final_testing_outputs, ori_training_inputs, ori_training_outputs 

def training_dnn_mseloss(training_inputs, training_outputs, testing_inputs, testing_outputs, outfile, in_model_file=None):
    # training and testing datasets
    training_data = FileStatDataset(training_inputs, training_outputs)
    training_dataloader = DataLoader(training_data, batch_size=64,shuffle=True)
    testing_data = FileStatDataset(testing_inputs, testing_outputs)
    testing_dataloader = DataLoader(testing_data, batch_size=64, shuffle=True)
    # initialize model
    if not in_model_file:
        model = NeuralNetwork(14, 1).to(device)
    else:
        model = NeuralNetwork(14, 1).to(device)
        model.load_state_dict(torch.load(in_model_file))
    # define the loss function
    loss_fn = nn.MSELoss()
    # model = NeuralNetwork(14, 21).to(device)
    # optimizer = torch.optim.SGD(model.parameters(), lr=learning_rate)
    optimizer = torch.optim.Adam(model.parameters(), lr=1e-3)
    epochs = 5
    for j in range(epochs):
        print(f"------------------ Training Epoch {j} ----------------------------")
        training_acc = train_loop_mse(training_dataloader, model, loss_fn, optimizer)
        testing_acc, testing_acc_perc = test_loop_mse(testing_dataloader, model, loss_fn, all_bucket[0])
        print(f"mseloss: testing {testing_acc} training {training_acc}")
    # import torch
    torch.save(model.state_dict(), outfile)

########## random forest ##########

bucket_bw = [1 * (2**i) for i in range(0, 20)]
bucket_fsize = [16 * (4**i) / 1024 for i in range(0, 10)]
bucket_owratio = [0.25 * i for i in range(0, 4)]
bucket_isolatoion = [0, 0.8, 1]

all_bucket = [bucket_bw,  bucket_owratio, bucket_fsize, bucket_isolatoion]
# configurations for bucketizing the output features and oversampling
# bucketize a 
def bucketize(input, bucketizer):
    # res = [bisect.bisect_left(bucketizer[i], input[i]) for i in range(len(input))]
    if bucketizer is None:
        return input
    res = bisect.bisect_left(bucketizer, input)
    return res

def reverse_bucketize(input1, bucketizer):
    input1 = int(input1)
    if bucketizer is None:
        return input1
    if input1 < len(bucketizer):
        res = bucketizer[input1] + 0.5 * (bucketizer[1] - bucketizer[0])
    else:
        res = bucketizer[-1] + 0.5 * (bucketizer[1] - bucketizer[0])
    return res

def pretraining_rf(in_folder, workload):
    final_testing_inputs, final_testing_outputs, ori_training_inputs, ori_training_outputs = generate_ml_input_output_for_target_workload(in_folder, workload)
    workload_folder = os.path.join(in_folder, workload)
    for i in range(4):
        print(f"Prediction {i}")
        seed_value = 43
        # Set seed for Python's random module
        random.seed(seed_value)
        
        # Set seed for NumPy's random module
        np.random.seed(seed_value)

        # save_file = workload_folder + f"mse_random_forest_model_{i}.joblib"
        save_file = os.path.join(workload_folder, f"mse_random_forest_model_{i}.joblib")

        # model = RandomForestClassifier(n_estimators=100,min_samples_split=100,max_depth=10)
        # model = RandomForestClassifier()
        model = RandomForestRegressor()
        visualize(ori_training_outputs[i])
        # out = []
        # for j in range(len(ori_training_outputs[i])):
        #     out.append(bucketize(ori_training_outputs[i][j], all_bucket[i]))
        # out = bucketize(ori_training_outputs[i], all_bucket[i])
        model.fit(ori_training_inputs[i], ori_training_outputs[i])

        # Save the model
        with open(save_file, 'wb') as f:
            pickle.dump(model, f)

def pretraining_gbt(in_folder, workload):
    final_testing_inputs, final_testing_outputs, ori_training_inputs, ori_training_outputs = generate_ml_input_output_for_target_workload(in_folder, workload)
    workload_folder = os.path.join(in_folder, workload)
    for i in range(4):
        print(f"Prediction {i}")
        seed_value = 43
        # Set seed for Python's random module
        random.seed(seed_value)
        
        # Set seed for NumPy's random module
        np.random.seed(seed_value)

        # save_file = workload_folder + f"mse_random_forest_model_{i}.joblib"
        save_file = os.path.join(workload_folder, f"mse_gradient_boost_model_{i}.joblib")

        # model = RandomForestClassifier(n_estimators=100,min_samples_split=100,max_depth=10)
        # model = RandomForestClassifier()
        model = GradientBoostingRegressor()
        visualize(ori_training_outputs[i])
        # out = []
        # for j in range(len(ori_training_outputs[i])):
        #     out.append(bucketize(ori_training_outputs[i][j], all_bucket[i]))
        # out = bucketize(ori_training_outputs[i], all_bucket[i])
        model.fit(ori_training_inputs[i], ori_training_outputs[i])

        # Save the model
        with open(save_file, 'wb') as f:
            pickle.dump(model, f)

####### fine tuning ########

def visualize(arr):
    hist, bin_edges = np.histogram(arr, bins=10)

    # Print distribution
    for i in range(len(hist)):
        print(f"Range {bin_edges[i]:.2f} - {bin_edges[i+1]:.2f}: {hist[i]} occurrences")

def has_nan(arr):
    arr = np.array(arr)
    return np.isnan(arr).any()

# general function for training for all algorithms
def train_all_predictors(in_folder, workload, modelstr) -> None:
    print("******* training all predictors for workload ", workload, " and model ", modelstr, " ********")
    if modelstr == "mse_rf":
        pretraining_rf(in_folder, workload)
        return
    elif modelstr == "mse_gbt":
        pretraining_gbt(in_folder, workload)
        return
    final_testing_inputs, final_testing_outputs, ori_training_inputs, ori_training_outputs = generate_ml_input_output_for_target_workload(in_folder, workload)
    workload_folder = os.path.join(in_folder, workload)
    print(f"Testing workload {workload} with model {modelstr}")
    for i in range(4):
        print(f"Prediction {i}")
        seed_value = 43
        # Set seed for Python's random module
        random.seed(seed_value)
        
        # Set seed for NumPy's random module
        np.random.seed(seed_value)
        
        if modelstr == "mse_dnn":
            training_dnn_mseloss(ori_training_inputs[i], ori_training_outputs[i], final_testing_inputs[i], final_testing_outputs[i], workload_folder + f"/mse_pretrain_model_{i}.pth")
        else:
            print("Invalid model string")
            exit(1)

bin_units = [15, 0.05, 1, 0.8]
def test_fine_tuning(base_model_dir, modelstr) -> List[List[float]]:
    print("******* testing fine tuning for model ", modelstr, " ********")
    target_folder = base_model_dir
    all_mesloss = []
    all_acc = []
    for i in range(4):
        all_mesloss.append([])
        all_acc.append([])
        seed_value = 43
        # Set seed for Python's random module
        random.seed(seed_value)
        
        # Set seed for NumPy's random module
        np.random.seed(seed_value)
        if modelstr == "mse_dnn":
            base_model = base_model_dir + f"/mse_pretrain_model_{i}.pth"
            model = NeuralNetwork(14, 1).to(device)
            model.load_state_dict(torch.load(base_model))
        elif modelstr == "mse_rf":
            save_file = base_model_dir + f"/mse_random_forest_model_{i}.joblib"
            with open(save_file, 'rb') as f:
                model = pickle.load(f)
        elif modelstr == "mse_gbt":
            save_file = base_model_dir + f"/mse_gradient_boost_model_{i}.joblib"
            with open(save_file, 'rb') as f:
                model = pickle.load(f)
        else:
            print("Invalid model string")
            exit(1)
        # test_one_output(base_model, target_folder, i)
        for roundnum in range(6):
            print(f"------------------ Fine Tuning roundnum {roundnum} ----------------------------")
            training_inputs = np.load(target_folder + f"/intermediate/{roundnum}_training_input_features.npy", allow_pickle=True)
            training_outputs = np.load(target_folder + f"/intermediate/{roundnum}_training_output_features.npy", allow_pickle=True)
            testing_inputs = np.load(target_folder + f"/intermediate/{roundnum}_training_input_features.npy", allow_pickle=True)
            testing_outputs = np.load(target_folder + f"/intermediate/{roundnum}_training_output_features.npy", allow_pickle=True)
            if len(training_inputs) < 100:
                # this is a round with almost no data, remove this outlier
                continue
            if len(training_inputs) % 64 == 1:
                training_inputs = training_inputs[0:-1]
                training_outputs = training_outputs[0:-1]
                testing_inputs = testing_inputs[0:-1]
                testing_outputs = testing_outputs[0:-1]
            training_input_t = np.transpose(training_inputs)
            testing_input_t = np.transpose(testing_inputs)
            for j in range(len(training_input_t)):
                training_input_t[j] = normalize(training_input_t[j], j)
                testing_input_t[j] = normalize(testing_input_t[j], j)
            training_inputs = np.transpose(training_input_t)
            testing_inputs = np.transpose(testing_input_t)
            transposed_training_outputs = np.transpose(training_outputs)
            transposed_testing_outputs = np.transpose(testing_outputs)
            training_outputs = transposed_training_outputs[i]
            testing_outputs = transposed_testing_outputs[i]
            if i == 0:
                training_outputs = training_outputs / (1024 * 1024)
                testing_outputs = testing_outputs / (1024 * 1024)
            if i == 2:
                training_outputs = training_outputs / (1024 * 1024 * 1024)
                testing_outputs = testing_outputs / (1024 * 1024 * 1024)
            if modelstr == "mse_dnn":
                testing_data = FileStatDataset(testing_inputs, testing_outputs)
                testing_dataloader = DataLoader(testing_data, batch_size=64, shuffle=True)
                loss_fn = nn.MSELoss()
                test_acc, test_acc_perc = test_loop_mse(testing_dataloader, model, loss_fn, all_bucket[i])
                print(f"test accuracy: {test_acc}")
                all_mesloss[i].append(test_acc)
                all_acc[i].append(test_acc_perc)
                # enhance the training dataset, otherwise, the model is not updating
                # while len(training_inputs) < 1e4:
                #     training_inputs = np.concatenate((training_inputs, training_inputs), axis=0)
                #     training_outputs = np.concatenate((training_outputs, training_outputs), axis=0)
                training_dnn_mseloss(training_inputs, training_outputs, testing_inputs, testing_outputs, target_folder + f"/intermediate/mse_{roundnum}_model_{i}.pth", base_model)
                base_model = target_folder + f"/intermediate/mse_{roundnum}_model_{i}.pth"
                model = NeuralNetwork(14, 1).to(device)
                model.load_state_dict(torch.load(base_model))
            elif modelstr == "mse_rf":
                predictions = model.predict(testing_inputs)
                # mapped_output = []
                # for j in range(len(predictions)):
                #     mapped_output.append(reverse_bucketize(predictions[j],all_bucket[i]))
                # print(len(mapped_output))
                loss = np.mean((testing_outputs - predictions) ** 2)
                all_mesloss[i].append(loss)
                correct = 0
                total = 0
                for j in range(len(predictions)):
                    tmp_out = bucketize(predictions[j], all_bucket[i])
                    tmp_y = bucketize(testing_outputs[j], all_bucket[i])
                    if tmp_out == tmp_y:
                        correct += 1
                    total += 1
                print(f"MSELoss {loss}")
                all_acc[i].append(correct / total)
            elif modelstr == "mse_gbt":
                predictions = model.predict(testing_inputs)
                loss = np.mean((testing_outputs - predictions) ** 2)
                all_mesloss[i].append(loss)
                correct = 0
                total = 0
                for j in range(len(predictions)):
                    tmp_out = bucketize(predictions[j], all_bucket[i])
                    tmp_y = bucketize(testing_outputs[j], all_bucket[i])
                    if tmp_out == tmp_y:
                        correct += 1
                    total += 1
                all_acc[i].append(correct / total)
                print(f"MSELoss {loss}")
            else:
                print("Invalid model string")
                exit(1)
    return all_mesloss, all_acc


all_modelstr = ["mse_dnn", "mse_rf", "mse_gbt"]
# all_workloads = ["tpch", "nexmark", "ml"]
def run_training_testing(in_folder):
    all_workloads = os.listdir(in_folder)
    all_results = {}
    for workload in all_workloads:
        all_results[workload] = {}
        for modelstr in all_modelstr:
            train_all_predictors(in_folder, workload, modelstr)
            all_results[workload][modelstr] = test_fine_tuning(in_folder + "/" + workload, modelstr)
            
def run_training(in_folder) -> None:
    all_workloads = os.listdir(in_folder)
    for workload in all_workloads:
        for modelstr in all_modelstr:
            train_all_predictors(in_folder, workload, modelstr)

def run_testing(in_folder) -> List[Dict[str, List[List[float]]]]:
    all_workloads = os.listdir(in_folder)
    all_results = {}
    for workload in all_workloads:
        all_results[workload] = {}
        for modelstr in all_modelstr:
            all_mesloss, all_acc = test_fine_tuning(in_folder + "/" + workload, modelstr)
            all_results[workload][modelstr] = all_acc
    return all_results
