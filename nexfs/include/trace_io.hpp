#ifndef TRACE_IO_HPP
#define TRACE_IO_HPP

#include <istream>
#include <fstream>
#include <iostream>
#include <xtensor.hpp>
#include <xtensor/io/xnpy.hpp>
#include <filesystem>
#include <vector>
#include <chrono>
#include <string>
#include <include/utils.hpp>

void get_replay_traces(std::string trace_load_directory, std::vector<xt::xarray<double>>& replay_requests) {
    // std::vector<xt::xarray<double>> replay_traces;
    // if the directory does not exist, return
    for (const auto& entry : fs::directory_iterator(trace_load_directory)) {
        std::cout << entry.path() << std::endl;
        if (entry.path().filename() == "mapping.json") {
            continue;
        }
        xt::xarray<double> arr = xt::load_npy<double>(entry.path().string());
        replay_requests.push_back(arr);
    }
}

void get_ground_truth_prediction(std::string trace_load_file, std::unordered_map<std::string, std::vector<double>>& ground_truth_vectors) {
    // std::vector<xt::xarray<double>> ground_truth_traces;
    // if the directory does not exist, return

    xt::xarray<double> arr = xt::load_npy<double>(trace_load_file);
    for (int i = 0; i < arr.shape(0); i++) {
        std::string fname = "/" + std::to_string(arr(i, 0));
        ground_truth_vectors[fname] = {arr(i, 1), arr(i, 2), arr(i, 3), arr(i, 4)};
    }
    // ground_truth_requests.push_back(arr);
}



#endif