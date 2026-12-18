import torch
import torch.nn as nn

model_names = ["rbw.pth", "wbw.pth", "overwriter.pth", "filesize.pth"]
device = (
    "cpu"
)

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

for model_name in model_names:
    model = NeuralNetwork(14, 21).to(device)
    nn_model = torch.load(model_name)
    model.load_state_dict(nn_model)
    model.eval()
    print(f"Model {model_name} loaded successfully.")