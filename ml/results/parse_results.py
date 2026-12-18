import json
import numpy as np

if __name__ == "__main__":
    # Load the json file
    with open("ml_result.json", "r") as f:
        data = json.load(f)
    
    # Print the data
    # print(data)
    # calculate the average mse loss for each workload
    acc = {}
    for workload in data:
        acc[workload] = {}
        for alg in data[workload]:
            acc[workload][alg] = []
            for result in data[workload][alg]:
                avg = np.mean(result[2:-1])
                acc[workload][alg].append(avg)
    
    # Print the mse loss
    # for workload in mse_loss:
    #     print(f"Workload: {workload}")
    #     for alg in mse_loss[workload]:
    #         print(f"Algorithm: {alg}")
    #         print(f"MSE Loss: {mse_loss[workload][alg]}")

    avg_acc = {}
    for workload in acc:
        for alg in acc[workload]:
            if alg not in avg_acc:
                avg_acc[alg] = []
            avg_acc[alg].append(acc[workload][alg])
    avg_acc = {alg: np.mean(avg_acc[alg], axis=0) for alg in avg_acc}

    # average for all workloads
    print(f"Average Acc for all workloads:")
    for alg in avg_acc:
        print(f"Algorithm: {alg}")
        print(f"MSE Loss: {avg_acc[alg]}")
        print(f"Average Acc: {np.mean(avg_acc[alg])}")
