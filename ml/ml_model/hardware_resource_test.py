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

learning_rate = 1e-9
batch_size = 64
epochs = 10

# device for the model to run on 
device = (
    "cpu"
)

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

def test_cpu_utils(model_dir):
    # define the training hypermparameters 
    p = psutil.Process(os.getpid())
    p.cpu_affinity([0])

    model = NeuralNetwork(14, 21).to(device)
    model.load_state_dict(torch.load(model_dir + "/pretrain_model_0.pth"))

    # test training + inference time
    # load the training data
    train_input_data = np.load(model_dir + "/intermediate/0_training_input_features.npy", allow_pickle=True)
    train_output_data = np.load(model_dir + "/intermediate/0_training_input_features.npy", allow_pickle=True)