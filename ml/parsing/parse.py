import argparse
from strace import parse_strace, parse_strace_replay
from model_inputs import parse_ml_features
from verify import verify_one_parsed_ml_files
from blktrace import parse_blktrace

if __name__ == "__main__":
    # Create an ArgumentParser object
    parser = argparse.ArgumentParser(description="""Input argument for parsing strace file, and output \n
                                     (1) per-file analysis data.\n
                                     (2) .npy data for further ML analysis.\n
                                     (3) xtensor format for file system trace replay.""")
    
    # Add arguments
    parser.add_argument('-s', "--stage", help="Specify the stage of the parsing process. [file, ml, fs, all]", required=True)
    parser.add_argument('-i', "--input", help="Specify the input strace folder.", required=True)
    parser.add_argument('-o', "--output", help="Specify the output folder.", required=False)
    parser.add_argument('-n', "--numthreads", help="Specify the number of threads to use for parsing.", required=False, default=64, type=int)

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

    if args.stage == "file":
        parse_strace(args.input, args.output, args.stage)

    elif args.stage == "ml":
        parse_ml_features(args.input + "mapping.json", args.input + "data.npy", args.input + "blk_mapping.json", args.input + "blk_data.npy", args.output, args.numthreads)
    
    elif args.stage == "blk":
        parse_blktrace(args.input + "data.syslog", args.output) 
    
    elif args.stage == "verify":
        verify_one_parsed_ml_files(args.output)
    
    elif args.stage == "fs":
        parse_strace_replay(args.input, args.output, args.stage)
    
    # parse_strace(args.input, args.output, args.stage)
    