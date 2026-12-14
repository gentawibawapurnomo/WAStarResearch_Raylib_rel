#pragma once
#include <filesystem>
#include <string>
#include <vector>
struct Process {
    void *handle = nullptr;
    int pid = -1;
    Process() = default;
    Process(const Process &) = delete;
    Process &operator=(const Process &) = delete;
    ~Process();
    bool active() const;
    bool start(const std::filesystem::path &program, const std::vector<std::string> &args,
               const std::filesystem::path &cwd, const std::filesystem::path &log, std::string &error);
    bool poll(int &code);
};
void open_local(const std::filesystem::path &path);
std::filesystem::path executable_path();
