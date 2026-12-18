import numpy as np
from scipy.stats import spearmanr

def pruning_insensitive_parameters(in_folder, out_folder):
    # get the input and output features

    ml_files_in = np.load(in_folder + "/input_features.npy", allow_pickle=True)

    ml_files_out = np.load(in_folder + "/output_features.npy", allow_pickle=True)

    # for each output, calculate the spearman correlation with the input features

    all_correlations = []
    
    for i in range(len(ml_files_out)):
        all_correlations.append([])
        for j in range(len(ml_files_in)):
            corr, _ = spearmanr(ml_files_out[i], ml_files_in[j])
            print(f"Output file {i} and input file {j} spearman correlation {corr}")
            all_correlations[i].append(corr)
    
    # store the correlation matrix
    np.save(out_folder + "/correlation_matrix.npy", np.array(all_correlations))

    

    
