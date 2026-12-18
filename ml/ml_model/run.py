import argparse
# from strace import parse_strace
# from model_inputs import parse_ml_features
# from verify import verify_one_parsed_ml_files
from models import run_training, run_testing
from fs_input import get_ground_truth
import json
import os

if __name__ == "__main__":
    # Create an ArgumentParser object
    parser = argparse.ArgumentParser(description="""Input argument for parsing strace file, and output \n
                                     (1) per-file analysis data.\n
                                     (2) .npy data for further ML analysis.\n
                                     (3) xtensor format for file system trace replay.""")

    # Add arguments
    parser.add_argument('-s', "--stage", help="Specify the stage of the parsing process. [pruning, training, testing]", required=True)
    parser.add_argument('-i', "--input", help="Specify the input strace folder.", required=True)
    parser.add_argument('-o', "--output", help="Specify the output result/model folder.", required=False)
    # parser.add_argument('-n', "--numthreads", help="Specify the number of threads to use for parsing.", required=False, default=64, type=int)

    # Parse the arguments
    args = parser.parse_args()
    # if output folder is not specified, use the input folder
    if args.output is None:
        args.output = args.input

    # Print the arguments
    print(f"Input arguments:")
    print(f"Stage: {args.stage}")
    print(f"Input folder: {args.input}")
    print(f"Output folder: {args.output}")

    if args.stage == "pruning":
        # parse_strace(args.input, args.output, args.stage)
        pass

    elif args.stage == "training":
        run_training(args.input)
        pass
    
    elif args.stage == "testing":
        result_acc = run_testing(args.input)
        print(result_acc)
        output_file = os.path.join(args.output, "ml_result.json")
        with open(output_file, 'w') as f:
            json.dump(result_acc, f)
        pass
    
    elif args.stage == "fsinput":
        out_file = os.path.join(args.output, "ground_truth.npy")
        get_ground_truth(args.input, out_file)
        pass

    # elif args.stage == "ml":
    #     parse_ml_features(args.input + "mapping.json", args.input + "data.npy", args.output, args.numthreads)
    
    # elif args.stage == "verify":
    #     verify_one_parsed_ml_files(args.output)

    # parse_strace(args.input, args.output, args.stage)
    