#pragma once
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>
namespace protocol {
inline constexpr int weights[] = {10, 11, 12, 14, 18, 34};
inline constexpr int seeds[] = {1945, 2027, 4099};
inline constexpr int loads[] = {25, 50, 100};
inline constexpr std::pair<int, int> grids[] = {{1200, 2000}, {5000, 5000}};
inline constexpr int workers = 8, repeats = 3, obstacle = 35, quantum = 32, near_max = 15, medium_max = 45,
                     order_seed = 772026;
inline constexpr int full_batches = 648, smoke_batches = 36, full_requests = 37800, smoke_requests = 2100;
inline std::string config_text() {
    return "[proposal_v1]\n"
           "grids=1200x2000,5000x5000\nweights=1.0,1.1,1.2,1.4,1.8,3.4\nmodes=serial,parallel\nserial_"
           "threads=1\nparallel_workers=8\n"
           "npc_loads=25,50,100\nseeds=1945,2027,4099\nrepetitions=3\nobstacle_percent=35\nmovement=4\nstep_"
           "cost=1\nheuristic=Manhattan\n"
           "near_max_percent=15\nmedium_max_percent=45\nrequests_per_map=100\nqueue=FIFO\nactive_routes=1\n"
           "round_quantum=32\norder_seed=772026\nwarmup_routes=1\n"
           "[smoke_not_article_data]\ngrid=64x80\nseed=1945\nrepetitions=1\n";
}
inline void verify(const std::filesystem::path &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f)
        throw std::runtime_error("Missing config/proposal.ini");
    std::string raw((std::istreambuf_iterator<char>(f)), {}), norm;
    for (char c : raw)
        if (c != '\r')
            norm += c;
    if (norm != config_text())
        throw std::runtime_error("Config differs from locked proposal. Restore config/proposal.ini; changing "
                                 "the study requires a new protocol.");
}
inline std::filesystem::path project_root(std::filesystem::path exe) {
    auto p = std::filesystem::absolute(exe).parent_path();
    while (!p.empty()) {
        if (std::filesystem::exists(p / "config" / "proposal.ini"))
            return p;
        auto parent = p.parent_path();
        if (parent == p)
            break;
        p = parent;
    }
    return std::filesystem::current_path();
}
} // namespace protocol
