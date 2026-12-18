import json
import numpy as np

if __name__ == "__main__":
    # Load the json file
    with open("ml_result.json", "r") as f:
        data = json.load(f)
    
    # Print the data
    # print(data)
    # calculate the average mse loss for each workload
    mse_loss = {}
    for workload in data:
        mse_loss[workload] = {}
        for alg in data[workload]:
            mse_loss[workload][alg] = []
            for result in data[workload][alg]:
                avg = np.mean(result)
                if avg != 0:
                    avg = np.sqrt(avg)
                mse_loss[workload][alg].append(avg)
    
    # Print the mse loss
    # for workload in mse_loss:
    #     print(f"Workload: {workload}")
    #     for alg in mse_loss[workload]:
    #         print(f"Algorithm: {alg}")
    #         print(f"MSE Loss: {mse_loss[workload][alg]}")

    # average for all workloads
    avg_mse_loss = {}
    for workload in mse_loss:
        for alg in mse_loss[workload]:
            if alg not in avg_mse_loss:
                avg_mse_loss[alg] = []
            avg_mse_loss[alg].append(mse_loss[workload][alg])
    avg_mse_loss = {alg: np.mean(avg_mse_loss[alg], axis=0) for alg in avg_mse_loss}
    print(f"Average MSE Loss for all workloads:")
    for alg in avg_mse_loss:
        print(f"Algorithm: {alg}")
        print(f"MSE Loss: {avg_mse_loss[alg]}")
