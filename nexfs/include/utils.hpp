#ifndef UTIL_HPP
#define UTIL_HPP

// const string ansi_clearline_str = "\033[2K\r";
// const char *ansi_clearline = ansi_clearline_str.c_str();

// const string ansi_clearscreen_str = "\033[2J\033[H";
// const char *ansi_clearscreen = ansi_clearscreen_str.c_str();

// const string ansi_reset_cursor_str = "\033[H";

// Utility function to get current timestamp in milliseconds

#include <iostream>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <string>
#include <cstdarg>
#include <include/inode.hpp>



long long convert_start_time_to_microseconds(const std::string& start_time) {
    std::tm tm = {};
    int microseconds;

    std::istringstream ss(start_time);
    ss >> std::get_time(&tm, "%H:%M:%S");
    ss.ignore(1); // Ignore the dot
    ss >> microseconds;

    long long total_microseconds = (tm.tm_hour * 3600LL + tm.tm_min * 60LL + tm.tm_sec) * 1000000LL + microseconds;
    return total_microseconds;
}

std::string convert_microsecond_to_start_time_string(long long microseconds) {
    long long seconds = microseconds / 1000000LL;
    int hour = seconds / 3600;
    int minute = (seconds % 3600) / 60;
    int second = seconds % 60;
    int microsecond = microseconds % 1000000;
    std::ostringstream ss;
    ss << std::setfill('0') << std::setw(2) << hour << ":" << std::setw(2) << minute << ":" << std::setw(2) << second << "." << std::setw(6) << microsecond;
    return ss.str();
}

std::string get_last_two_components(const std::string& path) {
    size_t pos1 = path.rfind('/');
    if (pos1 == std::string::npos) return path; // No '/' found
    return path.substr(pos1);
}

std::vector<std::string> split(const std::string &str, char delimiter) {
    std::vector<std::string> tokens;
    std::string token;
    std::istringstream tokenStream(str);
    while (std::getline(tokenStream, token, delimiter)) {
        tokens.push_back(token);
    }
    return tokens;
}

std::vector<std::string> syscall_list = {
    "read",
    "pread64",
    "write",
    "pwrite64",
    "openat",
    "close",
    "fstat",
    "fsync",
    "lseek",
    "fadvise64",
    "fallocate",
    "unlink",
    "readahead",
    "fallocate" // Note: "fallocate" appears twice
};

namespace fs = std::experimental::filesystem;

std::vector<std::string> get_filenames_in_directory(const std::string& directory_path) {
    std::vector<std::string> filenames;

    try {
        for (const auto& entry : fs::directory_iterator(directory_path)) {
            filenames.push_back(entry.path().filename().string());
        }
    } catch (const fs::filesystem_error& e) {
        std::cerr << "Error accessing directory: " << e.what() << std::endl;
    }

    return filenames;
}

void signalHandler(int signum) {
    printf("Interrupt signal (%d) received.\n", signum);
    if (signum == SIGINT) {
        // save the parsed traces
        NexFS::stop_flag = true;
    }
}


#endif