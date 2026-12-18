import os
import torch
from torch import nn
from torch.utils.data import DataLoader, Dataset
from torchvision import datasets, transforms
from torchvision.transforms import ToTensor
import numpy as np
import json
import bisect
from imblearn.over_sampling import RandomOverSampler, SMOTE, ADASYN
import os
import psutil

##### model definations #####

with open("../parsing/syscall_filter.json", "r") as f:
    syscall_filter = json.load(f)

key_ops = syscall_filter["key_ops"]
skip_ops = syscall_filter["skip_ops"]
linux_open_flags = syscall_filter["linux_open_flags"]
linux_fadvise_flags = syscall_filter["linux_fadvise_flags"]
linux_fallocate_flags = syscall_filter["linux_fallocate_flags"]

# define the dataset srtucture of the input and output features
class FileStatDataset(Dataset):
    def __init__(self, input_features, output_features):
        self.input_features = np.array(input_features, dtype=np.float32)
        self.output_features = np.array(output_features, dtype=np.float32)
        assert(len(self.input_features) == len(self.output_features))
    def __len__(self):
        return len(self.input_features)
    def __getitem__(self, idx):
        return np.array([self.input_features[idx]]), np.array(self.output_features[idx], dtype=int)

# define the training hypermparameters 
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
            nn.ReLU(),
            nn.Linear(256, 256),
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
# training the model on the dataset for 1 epoch
# Training the model on the dataset for 1 epoch
def train_loop(dataloader, model, loss_fn, optimizer):
    size = len(dataloader.dataset)
    # Set model to training mode
    model.train()
    all_loss = []
    correct = 0  # Track number of correct predictions
    total_samples = 0  # Total samples processed

    for batch, (X, y) in enumerate(dataloader):
        # Forward pass: prediction and loss
        pred = model(X)
        loss = loss_fn(pred, y)

        # Backpropagation
        loss.backward()
        optimizer.step()
        optimizer.zero_grad()

        # Track accuracy
        predicted_labels = torch.argmax(pred, dim=1)  # Get predicted class
        correct += (predicted_labels == y).sum().item()
        total_samples += y.size(0)

        if batch % 100 == 0:
            loss_value = loss.item()
            current = batch * len(X)
            print(f"Training loss: {loss_value:>7f} at batch [{current:>5d}/{size}]")

    # Compute and print average accuracy over training epoch
    avg_train_accuracy = correct / total_samples
    print(f"Training Accuracy: {avg_train_accuracy:.4f}")

    return avg_train_accuracy


# Validate/testing the model on validation/testing set
def test_loop(dataloader, model, loss_fn, numclasses):
    model.eval()
    size = len(dataloader.dataset)
    num_batches = len(dataloader)
    test_loss = 0
    correct = 0  # Track number of correct predictions

    # Total accuracy
    all_acc = []
    # Accuracy by class
    accuracy_bins = [[] for _ in range(numclasses)]
    # Average deviation by class
    average_dev = [[] for _ in range(numclasses)]

    with torch.no_grad():
        for X, y in dataloader:
            pred = model(X)

            # Convert to numpy
            pred_vec = pred.clone().detach().numpy()
            ground_truth_vec = y.clone().detach().numpy()

            for i in range(len(pred_vec)):
                gc = ground_truth_vec[i]
                pre = np.argmax(pred_vec[i])
                if gc == pre:
                    all_acc.append(1)
                    accuracy_bins[gc].append(1)
                    average_dev[gc].append(0)
                    correct += 1  # Increment correct count
                else:
                    all_acc.append(0)
                    accuracy_bins[gc].append(0)
                    average_dev[gc].append(np.abs(gc - pre))

            test_loss += loss_fn(pred, y).item()

    # Calculate per-class accuracy and deviation
    avg_acc_per_class = []
    avg_dev_per_class = []
    for idx, accuracys in enumerate(accuracy_bins):
        acc = "nan" if len(accuracys) == 0 else (len([i for i in accuracys if i == 1]) / len(accuracys))
        dev = "nan" if len(accuracys) == 0 else np.mean(average_dev[idx])

        if acc != "nan":
            avg_acc_per_class.append(acc)
        if dev != "nan":
            avg_dev_per_class.append(dev)

        print(f"Files in range {idx} - {(idx + 1)} \%, #files {len(accuracys)}, acc {acc}, dev {dev}")

    avg_class_acc = np.mean(avg_acc_per_class)
    avg_class_dev = np.mean(avg_dev_per_class)

    print(f"Average accuracy per class: {avg_class_acc:.4f}")
    print(f"Average deviation per class: {avg_class_dev:.4f}")

    # Compute overall accuracy
    overall_acc = correct / size
    print(f"Overall Test Accuracy: {overall_acc:.4f}")

    # Compute average loss
    test_loss /= num_batches
    print(f"Test Error: loss {test_loss:>8f} \n")

    return overall_acc, avg_class_acc


bucket_bw = [1024 * 10 * i for i in range(0, 20)]
bucket_fsize = [1024 * 10 * i for i in range(0, 20)]
bucket_owratio = [0.05 * i for i in range(0, 20)]
bucket_isolatoion = None

all_bucket = [bucket_bw, bucket_fsize, bucket_owratio, bucket_isolatoion]
# configurations for bucketizing the output features and oversampling
# bucketize a 
def bucketize(input, bucketizer):
    # res = [bisect.bisect_left(bucketizer[i], input[i]) for i in range(len(input))]
    if bucketizer is None:
        return input
    res = bisect.bisect_left(bucketizer, input)
    return res

# bucket = [0, 16, 64, 256, 1024]
# bucket_bw = [0, 16, 64, 256, 1024]

ros = RandomOverSampler(random_state=1)

import os

def training_one_output(training_inputs, training_outputs, testing_inputs, testing_outputs, outfile, in_model_file=None):
    # all_workloads = os.listdir(in_folders)

    # training and testing datasets
    training_data = FileStatDataset(training_inputs, training_outputs)
    training_dataloader = DataLoader(training_data, batch_size=64,shuffle=True)
    testing_data = FileStatDataset(testing_inputs, testing_outputs)
    testing_dataloader = DataLoader(testing_data, batch_size=64, shuffle=True)
    # initialize model
    if not in_model_file:
        model = NeuralNetwork(14, 21).to(device)
    else:
        model = NeuralNetwork(14, 21).to(device)
        model.load_state_dict(torch.load(in_model_file))
    # define the loss function
    loss_fn = nn.CrossEntropyLoss()
    # model = NeuralNetwork(14, 21).to(device)
    optimizer = torch.optim.SGD(model.parameters(), lr=learning_rate)
    epochs = 50
    for j in range(epochs):
        print(f"------------------ Training Epoch {j} ----------------------------")
        training_acc = train_loop(training_dataloader, model, loss_fn, optimizer)
        testing_acc = test_loop(testing_dataloader, model, loss_fn)
        print(f"accuracy: testing {testing_acc} training {training_acc}")
    # import torch
    torch.save(model.state_dict(), outfile)

def pretraining_data(in_folder, target_workload):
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
        inputs = np.load(in_folder + "/" + workload + "/training_input_features.npy", allow_pickle=True)
        outputs = np.load(in_folder + "/" + workload + "/training_output_features.npy", allow_pickle=True)
        # randomly select 80% of the data for training
        if len(inputs) == 0:
            continue
        if len(inputs) < 1000:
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
    print("bucketizing the outputs")
    for i in range(len(training_outputs)):
        for j in range(4):
            training_outputs[i][j] = bucketize(training_outputs[i][j], all_bucket[j])
    for i in range(len(testing_outputs)):
        for j in range(4):
            testing_outputs[i][j] = bucketize(testing_outputs[i][j], all_bucket[j])
    print("oversampling the outputs")
    # oversample the training data
    transposed_training_outputs = np.transpose(training_outputs)
    transposed_testing_outputs = np.transpose(testing_outputs)
    final_training_inputs = []
    final_training_outputs = []
    final_testing_inputs = []
    final_testing_outputs = []
    for i in range(4):
        upsampled_training_inputs, upsampled_training_outputs = ros.fit_resample(training_inputs, transposed_training_outputs[i])
        final_training_inputs.append(upsampled_training_inputs)
        final_training_outputs.append(upsampled_training_outputs)
        final_testing_inputs.append(testing_inputs)
        final_testing_outputs.append(transposed_testing_outputs[i])
    return final_training_inputs, final_training_outputs, final_testing_inputs, final_testing_outputs
    
    # training_inputs, training_outputs = ros.fit_resample(training_inputs, training_outputs)
    # training_one_output(training_inputs, training_outputs, testing_inputs, testing_outputs, in_folder + "/" + target_workload + "/pretrain_model.pth")

def pretraining(final_training_inputs, final_training_outputs, final_testing_inputs, final_testing_outputs):
    for i in range(4):
        training_one_output(final_training_inputs[i], final_training_outputs[i], final_testing_inputs[i], final_testing_outputs[i], f"pretrain_model_{i}.pth")
    # training_one_output(final_training_inputs, final_training_outputs, final_testing_inputs, final_testing_outputs, f"pretrain_model.pth")
    
def test_fine_tuning(base_model_dir, target_folder):
    for i in range(4):
        base_model = base_model_dir + f"/pretrain_model_{i}.pth"
        model = NeuralNetwork(14, 21).to(device)
        model.load_state_dict(torch.load(base_model))
        # test_one_output(base_model, target_folder, i)
        for round in range(6):
            print(f"------------------ Fine Tuning Round {round} ----------------------------")
            training_inputs = np.load(target_folder + f"/intermediate/{round}_training_input_features.npy", allow_pickle=True)
            training_outputs = np.load(target_folder + f"/intermediate/{round}_training_output_features.npy", allow_pickle=True)
            testing_inputs = np.load(target_folder + f"/intermediate/{round}_training_input_features.npy", allow_pickle=True)
            testing_outputs = np.load(target_folder + f"/intermediate/{round}_training_output_features.npy", allow_pickle=True)
            print("bucketizing the outputs")
            for k in range(len(training_outputs)):
                for l in range(4):
                    training_outputs[k][l] = bucketize(training_outputs[k][l], all_bucket[l])
            for k in range(len(testing_outputs)):
                for l in range(4):
                    testing_outputs[k][l] = bucketize(testing_outputs[k][l], all_bucket[l])
            transposed_training_outputs = np.transpose(training_outputs)
            transposed_testing_outputs = np.transpose(testing_outputs)
            training_outputs = transposed_training_outputs[i]
            testing_outputs = transposed_testing_outputs[i]
            testing_data = FileStatDataset(testing_inputs, testing_outputs)
            testing_dataloader = DataLoader(testing_data, batch_size=64, shuffle=True)
            loss_fn = nn.CrossEntropyLoss()
            test_acc = test_loop(testing_dataloader, model, loss_fn, 21)
            print(f"test accuracy: {test_acc}")
            training_one_output(training_inputs, training_outputs, testing_inputs, testing_outputs, target_folder + f"/intermediate/{round}_model_{i}.pth", base_model)
            base_model = target_folder + f"/intermediate/{round}_model_{i}.pth"

import datetime as dt

def test_cpu_utils(model_dir):
    # define the training hypermparameters 
    p = psutil.Process(os.getpid())
    p.cpu_affinity([0])

    model = NeuralNetwork(14, 21).to(device)
    model.load_state_dict(torch.load(model_dir + "/pretrain_model_0.pth"))

    # test training + inference time
    # load the training data
    training_inputs = np.load(model_dir + "/intermediate/0_training_input_features.npy", allow_pickle=True)
    training_outputs = np.load(model_dir + "/intermediate/0_training_input_features.npy", allow_pickle=True)
    for k in range(len(training_outputs)):
        for l in range(4):
            training_outputs[k][l] = bucketize(training_outputs[k][l], all_bucket[l])
    transposed_training_outputs = np.transpose(training_outputs)
    time_start = dt.datetime.now()
    for i in range(4):
        training_outputs = transposed_training_outputs[i]
        training_data = FileStatDataset(training_inputs, training_outputs)
        training_dataloader = DataLoader(training_data, batch_size=64, shuffle=True)
        loss_fn = nn.CrossEntropyLoss()
        optimizer = torch.optim.SGD(model.parameters(), lr=learning_rate)
        for j in range(5):
            print(f"------------------ Training Epoch {j} ----------------------------")
            training_acc = train_loop(training_dataloader, model, loss_fn, optimizer)
            # testing_acc = test_loop(training_dataloader, model, loss_fn, 21)
            print(f"accuracy:  training {training_acc}")
        testing_acc = test_loop(training_dataloader, model, loss_fn, 21)
    time_end = dt.datetime.now()
    print(f"Total time: {time_end - time_start}")
