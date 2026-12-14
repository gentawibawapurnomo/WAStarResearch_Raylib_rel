#include "search.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <locale>
#include <memory>
#include <numeric>
#include <random>
#include <set>
#include <sstream>
#include <string>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <process.h>
#else
#include <sys/resource.h>
#include <sys/wait.h>
#include <sys/utsname.h>
#include <unistd.h>
#endif
namespace fs = std::filesystem;
using namespace wa;
using Clock = std::chrono::steady_clock;
using std::string;
constexpr auto &WEIGHTS = protocol::weights;
constexpr auto &SEEDS = protocol::seeds;
struct Req {
    int id, start, goal, category, opt;
};
struct Memory {
    uint64_t rss, peak;
};
Memory memory() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS p{};
    p.cb = sizeof(p);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &p, sizeof(p)))
        throw std::runtime_error("GetProcessMemoryInfo failed");
    return {p.WorkingSetSize, p.PeakWorkingSetSize};
#else
    std::ifstream f("/proc/self/statm");
    uint64_t total = 0, res = 0;
    f >> total >> res;
    struct rusage u{};
    if (!f || getrusage(RUSAGE_SELF, &u))
        throw std::runtime_error("RSS measurement failed");
    return {res * static_cast<uint64_t>(sysconf(_SC_PAGESIZE)), static_cast<uint64_t>(u.ru_maxrss) * 1024};
#endif
}
double ms(Clock::duration d) {
    return std::chrono::duration<double, std::milli>(d).count();
}
string cat(int c) {
    return std::array<string, 3>{"near", "medium", "far"}.at(c);
}
int category(const Grid &m, int a, int b) {
    int d = 100 * m.manhattan(a, b), max = m.w + m.h - 2;
    return d <= protocol::near_max * max ? 0 : d <= protocol::medium_max * max ? 1 : 2;
}
uint64_t hash_map(const Grid &m) {
    uint64_t h = 14695981039346656037ULL;
    for (auto v : m.blocked) {
        h ^= v;
        h *= 1099511628211ULL;
    }
    return h;
}
string hexhash(const Grid &m) {
    std::ostringstream s;
    s << std::hex << hash_map(m);
    return s.str();
}
void require(bool b, const string &msg) {
    if (!b)
        throw std::runtime_error(msg);
}
std::ofstream output(const fs::path &p) {
    std::ofstream f(p, std::ios::binary);
    f.imbue(std::locale::classic());
    f << std::setprecision(12);
    if (!f)
        throw std::runtime_error("Cannot write " + p.string());
    return f;
}
void finish(std::ofstream &f) {
    f.flush();
    require(bool(f), "Write failed (disk full?)");
    f.close();
    require(bool(f), "Close failed");
}
string read_text(const fs::path &p) {
    std::ifstream f(p, std::ios::binary);
    require(bool(f), "Cannot read " + p.string());
    return string(std::istreambuf_iterator<char>(f), {});
}
void save_text(const fs::path &p, const string &s) {
    auto f = output(p);
    f << s;
    finish(f);
}
std::vector<string> split(string line) {
    std::vector<string> parts;
    std::istringstream in(line);
    string a;
    while (std::getline(in, a, ','))
        parts.push_back(a);
    return parts;
}
Grid load_map(const fs::path &dir, int w, int h) {
    Grid m(w, h);
    std::ifstream f(dir / "map.bin", std::ios::binary);
    require(bool(f), "map.bin missing");
    f.read(reinterpret_cast<char *>(m.blocked.data()), m.size());
    require(f.gcount() == m.size() && f.peek() == EOF, "map size mismatch");
    require(std::all_of(m.blocked.begin(), m.blocked.end(), [](uint8_t x) { return x <= 1; }),
            "invalid map bytes");
    require(read_text(dir / "map_hash.txt") == hexhash(m), "Map hash mismatch");
    return m;
}
std::vector<Req> load_reqs(const fs::path &dir, const Grid &m) {
    require(
        read_text(dir / "requests_hash.txt") ==
            [](const string &bytes) {
                uint64_t h = 14695981039346656037ULL;
                for (unsigned char c : bytes) {
                    h ^= c;
                    h *= 1099511628211ULL;
                }
                std::ostringstream s;
                s << std::hex << h;
                return s.str();
            }(read_text(dir / "requests.csv")),
        "Request file hash mismatch");
    std::ifstream f(dir / "requests.csv");
    string line;
    std::getline(f, line);
    std::vector<Req> q;
    while (std::getline(f, line)) {
        auto v = split(line);
        require(v.size() == 10, "Malformed requests.csv");
        Req r{std::stoi(v[0]), std::stoi(v[1]) + m.w * std::stoi(v[2]),
              std::stoi(v[3]) + m.w * std::stoi(v[4]), std::stoi(v[5]), std::stoi(v[9])};
        require(r.id == static_cast<int>(q.size() + 1) && m.free(r.start) && m.free(r.goal) &&
                    r.start != r.goal && r.category == category(m, r.start, r.goal) &&
                    r.opt >= m.manhattan(r.start, r.goal),
                "Invalid request");
        q.push_back(r);
    }
    require(q.size() == 100, "Expected 100 requests");
    return q;
}
string bytes_hash(const string &bytes) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : bytes) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    std::ostringstream s;
    s << std::hex << h;
    return s.str();
}
// Reproducible mt19937, integer threshold and rejection sampling (no implementation-dependent distribution).
uint32_t pick(std::mt19937 &rng, uint32_t n) {
    uint64_t lim = (uint64_t{1} << 32) / n * n;
    uint32_t r;
    do {
        r = rng();
    } while (r >= lim);
    return r % n;
}
void prepare(const fs::path &dir, int w, int h, int seed) {
    fs::create_directories(dir);
    Grid m(w, h);
    std::mt19937 rng(static_cast<uint32_t>(seed));
    uint64_t obstacles = 0;
    for (auto &v : m.blocked) {
        v = static_cast<uint64_t>(rng()) * 100 < (uint64_t{1} << 32) * protocol::obstacle;
        obstacles += v;
    }
    std::vector<Req> requests;
    size_t component_size = 0;
    {
        std::vector<uint8_t> seen(m.size());
        std::vector<int> biggest, q;
        for (int a = 0; a < m.size(); ++a) {
            if (!m.free(a) || seen[a])
                continue;
            q.clear();
            q.push_back(a);
            seen[a] = 1;
            for (size_t i = 0; i < q.size(); ++i)
                m.neighbors(q[i], [&](int n) {
                    if (!seen[n]) {
                        seen[n] = 1;
                        q.push_back(n);
                    }
                });
            if (q.size() > biggest.size())
                biggest.swap(q);
        }
        component_size = biggest.size();
        require(component_size > 1, "No connected free tiles");
        std::mt19937 query_rng(static_cast<uint32_t>(seed) ^ 0xA531CAFEu);
        std::set<std::pair<int, int>> used;
        for (int i = 0; i < 100; ++i) {
            int desired = i % 3;
            bool found = false;
            for (int attempt = 0; attempt < 2000000; ++attempt) {
                int a = biggest[pick(query_rng, static_cast<uint32_t>(biggest.size()))],
                    b = biggest[pick(query_rng, static_cast<uint32_t>(biggest.size()))];
                if (a == b || category(m, a, b) != desired || !used.emplace(a, b).second)
                    continue;
                requests.push_back({i + 1, a, b, desired, -1});
                found = true;
                break;
            }
            require(found, "Cannot sample requested distance stratum");
        }
    }
    auto mapfile = output(dir / "map.bin");
    mapfile.write(reinterpret_cast<const char *>(m.blocked.data()), m.size());
    finish(mapfile);
    save_text(dir / "map_hash.txt", hexhash(m));
    auto meta = output(dir / "map_meta.csv");
    meta << "width,height,seed,obstacle_probability,obstacle_count,actual_density,largest_component_size,map_"
            "hash\n"
         << w << ',' << h << ',' << seed << ",0.35," << obstacles << ',' << double(obstacles) / m.size()
         << ',' << component_size << ',' << hexhash(m) << '\n';
    finish(meta);
    Serial a(m);
    auto f = output(dir / "requests.csv");
    f << "npc_id,start_x,start_y,goal_x,goal_y,category_id,distance_class,manhattan,relative_distance,"
         "optimal_cost\n";
    for (auto &r : requests) {
        auto res = a.search(r.start, r.goal, 10);
        require(res.found, "Connected route failed in reference A*");
        r.opt = res.cost;
        require(validate(m, res, r.start, r.goal, r.opt, 10), "Invalid reference path");
        int d = m.manhattan(r.start, r.goal);
        f << r.id << ',' << r.start % w << ',' << r.start / w << ',' << r.goal % w << ',' << r.goal / w << ','
          << r.category << ',' << cat(r.category) << ',' << d << ',' << double(d) / (w + h - 2) << ','
          << r.opt << '\n';
        if (r.id % 25 == 0)
            std::cout << "  Reference A*: " << r.id << "/100\n" << std::flush;
    }
    finish(f);
    save_text(dir / "requests_hash.txt", bytes_hash(read_text(dir / "requests.csv")));
    save_text(dir / "DONE", "ok\n");
}
struct Job {
    int w, h, seed, rep, wt, n;
    bool parallel;
};
string map_id(const Job &j) {
    return std::to_string(j.w) + "x" + std::to_string(j.h) + "_s" + std::to_string(j.seed);
}
string job_id(const Job &j) {
    return map_id(j) + "_r" + std::to_string(j.rep) + "_w" + std::to_string(j.wt) + "_" +
           (j.parallel ? "parallel" : "serial") + "_n" + std::to_string(j.n);
}
string key_header = "batch_id,width,height,seed,repeat,weight,mode,workers,npc_count,map_hash,requests_hash";
string key_row(const Job &j, const string &hash, const string &qhash) {
    std::ostringstream f;
    f << job_id(j) << ',' << j.w << ',' << j.h << ',' << j.seed << ',' << j.rep << ',' << j.wt / 10.0 << ','
      << (j.parallel ? "parallel" : "serial") << ',' << (j.parallel ? P : 1) << ',' << j.n << ',' << hash
      << ',' << qhash;
    return f.str();
}
double quantile(std::vector<double> v, double q) {
    if (v.empty())
        return 0;
    std::sort(v.begin(), v.end());
    double i = q * (v.size() - 1);
    size_t k = static_cast<size_t>(i);
    return v[k] + (i - k) * (v[std::min(k + 1, v.size() - 1)] - v[k]);
}
struct Recorded {
    Result r;
    double start, finish;
    bool valid;
};
void batch(const fs::path &root, const Job &j) {
    auto dir = root / "batches" / job_id(j);
    fs::create_directories(dir);
    auto mapdir = root / "inputs" / map_id(j);
    Grid m = load_map(mapdir, j.w, j.h);
    Memory baseline = memory();
    auto req = load_reqs(mapdir, m);
    auto hash = hexhash(m), qh = read_text(mapdir / "requests_hash.txt");
    std::unique_ptr<Serial> serial;
    std::unique_ptr<Parallel> parallel;
    if (j.parallel)
        parallel = std::make_unique<Parallel>(m);
    else
        serial = std::make_unique<Serial>(m);
    // Consistent pre-batch warm-up on the first request, excluded from timing; process peak includes it.
    auto solve = [&](const Req &r) {
        return j.parallel ? parallel->search(r.start, r.goal, j.wt) : serial->search(r.start, r.goal, j.wt);
    };
    {
        auto warm = solve(req[0]);
        require(validate(m, warm, req[0].start, req[0].goal, req[0].opt, j.wt), "Warmup validation failed");
    }
    Memory before = memory();
    std::vector<Recorded> results;
    results.reserve(j.n);
    auto t0 = Clock::now();
    for (int i = 0; i < j.n; ++i) {
        auto t1 = Clock::now();
        auto r = solve(req[i]);
        auto t2 = Clock::now();
        bool valid = validate(m, r, req[i].start, req[i].goal, req[i].opt, j.wt);
        results.push_back({std::move(r), ms(t1 - t0), ms(t2 - t0), valid});
    }
    const double makespan = results.back().finish;
    Memory after = memory();
    auto raw = output(dir / "requests.csv");
    raw << key_header
        << ",npc_id,distance_class,start_x,start_y,goal_x,goal_y,manhattan,relative_distance,arrival_ms,"
           "start_ms,finish_ms,wait_ms,search_ms,latency_ms,found,valid,path_cost,optimal_cost,cost_ratio,"
           "suboptimality_pct,incumbent_cost,expanded,unique_expanded,reexpanded,open_pushes,cross_worker_"
           "messages,rounds";
    for (int i = 0; i < P; ++i) {
        raw << ",worker" << i << "_expanded";
    }
    raw << '\n';
    auto paths = output(dir / "paths.csv");
    paths << "batch_id,npc_id,start_x,start_y,steps_NESW\n";
    double sum_search = 0, sum_sub = 0, sum_cost = 0;
    uint64_t exp = 0, unique = 0, reexp = 0;
    int success = 0, invalid = 0;
    std::vector<double> waits, latencies, searches;
    for (int i = 0; i < j.n; ++i) {
        auto &x = results[i];
        auto &r = x.r;
        auto &q = req[i];
        int d = m.manhattan(q.start, q.goal);
        double search = x.finish - x.start;
        bool ok = r.found && x.valid;
        raw << key_row(j, hash, qh) << ',' << q.id << ',' << cat(q.category) << ',' << q.start % m.w << ','
            << q.start / m.w << ',' << q.goal % m.w << ',' << q.goal / m.w << ',' << d << ','
            << double(d) / (m.w + m.h - 2) << ",0," << x.start << ',' << x.finish << ',' << x.start << ','
            << search << ',' << x.finish << ',' << r.found << ',' << x.valid << ',';
        if (r.found) {
            raw << r.cost;
        }
        raw << ',' << q.opt << ',';
        if (ok)
            raw << double(r.cost) / q.opt;
        raw << ',';
        if (ok)
            raw << 100.0 * (r.cost - q.opt) / q.opt;
        raw << ',';
        if (r.found)
            raw << r.incumbent;
        raw << ',' << r.counts.expanded << ',' << r.counts.unique << ',' << r.counts.reexpanded << ','
            << r.counts.pushes << ',' << r.counts.messages << ',' << r.counts.rounds;
        for (auto n : r.worker_expanded) {
            raw << ',' << n;
        }
        raw << '\n';
        if (r.found) {
            paths << job_id(j) << ',' << q.id << ',' << q.start % m.w << ',' << q.start / m.w << ',';
            for (size_t k = 1; k < r.path.size(); ++k) {
                int a = r.path[k - 1], b = r.path[k];
                paths << (b == a - m.w ? 'N' : b == a + m.w ? 'S' : b == a + 1 ? 'E' : 'W');
            }
            paths << '\n';
        }
        sum_search += search;
        waits.push_back(x.start);
        latencies.push_back(x.finish);
        searches.push_back(search);
        exp += r.counts.expanded;
        unique += r.counts.unique;
        reexp += r.counts.reexpanded;
        if (ok) {
            ++success;
            sum_cost += r.cost;
            sum_sub += 100.0 * (r.cost - q.opt) / q.opt;
        }
        if (!x.valid)
            ++invalid;
    }
    finish(raw);
    finish(paths);
    auto f = output(dir / "batch.csv");
    f << key_header
      << ",makespan_ms,throughput_rps,success_count,success_pct,invalid_count,mean_search_ms,median_search_"
         "ms,p95_search_ms,median_wait_ms,p95_wait_ms,median_latency_ms,p95_latency_ms,total_expanded,mean_"
         "expanded,total_unique_expanded,total_reexpanded,mean_path_cost,mean_suboptimality_pct,map_baseline_"
         "rss_bytes,prebatch_rss_bytes,prebatch_peak_rss_bytes,peak_rss_bytes,peak_minus_map_rss_bytes,peak_"
         "growth_during_batch_bytes\n";
    f << key_row(j, hash, qh) << ',' << makespan << ',' << success * 1000.0 / makespan << ',' << success
      << ',' << 100.0 * success / j.n << ',' << invalid << ',' << sum_search / j.n << ','
      << quantile(searches, .5) << ',' << quantile(searches, .95) << ',' << quantile(waits, .5) << ','
      << quantile(waits, .95) << ',' << quantile(latencies, .5) << ',' << quantile(latencies, .95) << ','
      << exp << ',' << double(exp) / j.n << ',' << unique << ',' << reexp << ',';
    if (success) {
        f << sum_cost / success;
    }
    f << ',';
    if (success)
        f << sum_sub / success;
    f << ',' << baseline.rss << ',' << before.rss << ',' << before.peak << ',' << after.peak << ','
      << (after.peak >= baseline.rss ? after.peak - baseline.rss : 0) << ','
      << (after.peak >= before.peak ? after.peak - before.peak : 0) << '\n';
    finish(f);
    save_text(dir / "DONE", "ok\n");
    if (invalid)
        std::cerr << "WARNING: " << invalid << " invalid routes; inspect raw data.\n";
}
void self_test() {
    int checked = 0;
    for (int k = 0; k < 8; ++k) {
        Grid m(19 + k, 17 + k);
        std::mt19937 rng(100 + k);
        for (auto &v : m.blocked)
            v = (rng() % 100) < 35;
        Serial s(m);
        Parallel p(m);
        for (int t = 0; t < 14; ++t) {
            int a = pick(rng, m.size()), b = pick(rng, m.size());
            m.blocked[a] = m.blocked[b] = 0;
            int opt = bfs(m, a, b);
            for (int w : WEIGHTS) {
                auto x = s.search(a, b, w), y = p.search(a, b, w);
                require(validate(m, x, a, b, opt, w) && validate(m, y, a, b, opt, w),
                        "Self test BFS comparison failed");
                ++checked;
            }
        }
    }
    Grid m(5, 5);
    Serial s(m);
    Parallel p(m);
    for (int w : WEIGHTS) {
        require(validate(m, s.search(0, 0, w), 0, 0, 0, w) && validate(m, p.search(0, 0, w), 0, 0, 0, w),
                "start=goal test failed");
        for (int i = 0; i < 5; ++i)
            m.blocked[10 + i] = 1;
        require(!s.search(0, 24, w).found && !p.search(0, 24, w).found, "disconnected test failed");
    }
    std::cout << "PASS: " << checked << " paired weighted searches checked against BFS + edge cases.\n";
}
int child(const fs::path &exe, const std::vector<string> &args) {
#ifdef _WIN32
    auto quote = [](const std::wstring &a) {
        std::wstring r = L"\"";
        size_t slash = 0;
        for (wchar_t c : a) {
            if (c == L'\\') {
                ++slash;
                continue;
            }
            if (c == L'\"') {
                r.append(slash * 2 + 1, L'\\');
                r += c;
            } else {
                r.append(slash, L'\\');
                r += c;
            }
            slash = 0;
        }
        r.append(slash * 2, L'\\');
        r += L'\"';
        return r;
    };
    std::wstring command = quote(exe.wstring());
    for (auto &a : args) {
        command += L" ";
        command += quote(fs::u8path(a).wstring());
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    bool redirected = out && out != INVALID_HANDLE_VALUE && GetFileType(out) == FILE_TYPE_DISK;
    if (redirected) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        si.hStdOutput = out;
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    }
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, redirected ? TRUE : FALSE,
                        redirected ? CREATE_NO_WINDOW : 0, nullptr, nullptr, &si, &pi))
        return -1;
    CloseHandle(pi.hThread);
    DWORD code = 1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
#else
    std::vector<string> argv{exe.string()};
    argv.insert(argv.end(), args.begin(), args.end());
    std::vector<char *> ptr;
    for (auto &a : argv)
        ptr.push_back(a.data());
    ptr.push_back(nullptr);
    pid_t p = fork();
    if (p == 0) {
        execv(exe.c_str(), ptr.data());
        _exit(127);
    }
    if (p < 0)
        return -1;
    int status = 0;
    if (waitpid(p, &status, 0) < 0)
        return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}
#include "machine.hpp"
string env_info(const fs::path &exe) {
    std::ostringstream f;
    f << "protocol=WAStarResearch-v2\nexecutable_hash=" << bytes_hash(read_text(exe))
      << "\nlogical_processors=" << std::thread::hardware_concurrency()
      << "\nparallel_workers=8\nround_quantum=32\n";
    machine_info(f);
#ifdef NDEBUG
    f << "build=NDEBUG/Release\n";
#else
    f << "build=Debug/no NDEBUG\n";
#endif
    return f.str();
}
void merge(const fs::path &root, const std::vector<Job> &jobs, const string &name, const string &src) {
    auto f = output(root / (name + ".tmp"));
    bool first = true;
    for (auto &j : jobs) {
        auto d = root / "batches" / job_id(j);
        if (!fs::exists(d / "DONE"))
            continue;
        std::ifstream in(d / src, std::ios::binary);
        require(bool(in), "Completed batch missing CSV");
        string header;
        std::getline(in, header);
        if (first) {
            f << header << '\n';
            first = false;
        }
        f << in.rdbuf();
    }
    finish(f);
    auto dest = root / name;
    if (fs::exists(dest))
        fs::remove(dest);
    fs::rename(root / (name + ".tmp"), dest);
}
void run(const fs::path &exe, const fs::path &root, bool full) {
    protocol::verify(protocol::project_root(exe) / "config" / "proposal.ini");
    fs::create_directories(root);
    std::vector<Job> jobs;
    std::vector<std::pair<int, int>> sizes =
        full ? std::vector<std::pair<int, int>>(std::begin(protocol::grids), std::end(protocol::grids))
             : std::vector<std::pair<int, int>>{{64, 80}};
    for (auto [w, h] : sizes)
        for (int si = 0; si < (full ? 3 : 1); ++si)
            for (int rep = 1; rep <= (full ? protocol::repeats : 1); ++rep)
                for (int wt : WEIGHTS)
                    for (bool p : {false, true})
                        for (int n : protocol::loads)
                            jobs.push_back({w, h, SEEDS[si], rep, wt, n, p});
    std::mt19937 rng(protocol::order_seed);
    for (size_t i = jobs.size(); i > 1; --i)
        std::swap(jobs[i - 1], jobs[pick(rng, static_cast<uint32_t>(i))]);
    std::ostringstream plan;
    plan << "order,batch_id,width,height,seed,repeat,weight,mode,npc_count\n";
    int order = 0;
    for (auto &j : jobs)
        plan << ++order << ',' << job_id(j) << ',' << j.w << ',' << j.h << ',' << j.seed << ',' << j.rep
             << ',' << j.wt / 10.0 << ',' << (j.parallel ? "parallel" : "serial") << ',' << j.n << '\n';
    auto planfile = root / "plan.csv";
    if (fs::exists(planfile)) {
        require(read_text(planfile) == plan.str(), "Output folder belongs to another experiment");
        require(read_text(root / "environment.txt") == env_info(exe),
                "Environment differs; use a new output folder");
    } else {
        save_text(root / "environment.txt", env_info(exe));
        save_text(root / "plan.csv", plan.str());
        save_text(root / "profile.txt", full ? "FULL\n" : "SMOKE_NOT_ARTICLE_DATA\n");
    }
    int completed = 0;
    for (auto &j : jobs)
        if (fs::exists(root / "batches" / job_id(j) / "DONE"))
            ++completed;
    auto progress = [&] {
        std::cout << "PROGRESS " << completed << ' ' << jobs.size() << '\n' << std::flush;
    };
    progress();
    auto stop = [&] { return fs::exists(root / "STOP_REQUESTED"); };
    require(child(exe, {"--self-test"}) == 0, "Self test failed");
    std::set<string> prepared;
    for (auto &j : jobs)
        if (!stop() && prepared.insert(map_id(j)).second) {
            auto d = root / "inputs" / map_id(j);
            if (!fs::exists(d / "DONE")) {
                std::cout << "Prepare " << map_id(j) << '\n' << std::flush;
                require(child(exe, {"--prepare", d.u8string(), std::to_string(j.w), std::to_string(j.h),
                                    std::to_string(j.seed)}) == 0,
                        "Input preparation failed");
            }
        }
    int idx = 0;
    bool failed = false;
    for (auto &j : jobs) {
        if (stop())
            break;
        ++idx;
        if (fs::exists(root / "batches" / job_id(j) / "DONE"))
            continue;
        std::cout << '[' << idx << '/' << jobs.size() << "] " << job_id(j) << '\n' << std::flush;
        int code = child(exe, {"--batch", root.u8string(), std::to_string(j.w), std::to_string(j.h),
                               std::to_string(j.seed), std::to_string(j.rep), std::to_string(j.wt),
                               std::to_string(j.n), j.parallel ? "1" : "0"});
        if (code != 0) {
            std::cerr << "Batch failed, code " << code << ". Rerun same profile/folder to resume.\n";
            failed = true;
            break;
        }
        ++completed;
        progress();
    }
    merge(root, jobs, "raw_requests.csv", "requests.csv");
    merge(root, jobs, "raw_batches.csv", "batch.csv");
    std::cout << "CSV output: " << fs::absolute(root).u8string()
              << "\nRun tools/analyze.py on this folder for summaries.\n";
    if (failed)
        throw std::runtime_error("Incomplete experiment; partial CSV exported");
    if (stop())
        std::cout << "STOPPED: completed batches saved; clear STOP_REQUESTED before resuming.\n";
}
#include "review.hpp"
int app_main(int argc, char **argv) {
    try {
        std::locale::global(std::locale::classic());
        auto exe = fs::absolute(fs::u8path(argv[0]));
        if (argc > 1) {
            if (review::dispatch(argc, argv, exe))
                return 0;
            string cmd = argv[1];
            if (cmd == "--self-test") {
                self_test();
                return 0;
            }
            if (cmd == "--prepare" && argc == 6) {
                prepare(fs::u8path(argv[2]), std::stoi(argv[3]), std::stoi(argv[4]), std::stoi(argv[5]));
                return 0;
            }
            if (cmd == "--batch" && argc == 10) {
                Job j{std::stoi(argv[3]), std::stoi(argv[4]), std::stoi(argv[5]),     std::stoi(argv[6]),
                      std::stoi(argv[7]), std::stoi(argv[8]), std::stoi(argv[9]) != 0};
                require((j.n == 25 || j.n == 50 || j.n == 100) &&
                            std::find(std::begin(WEIGHTS), std::end(WEIGHTS), j.wt) != std::end(WEIGHTS),
                        "Invalid batch parameters");
                batch(fs::u8path(argv[2]), j);
                return 0;
            }
            if ((cmd == "--smoke" || cmd == "--full") && argc <= 3) {
                run(exe,
                    argc == 3 ? fs::u8path(argv[2])
                              : fs::path(cmd == "--full" ? "results/full" : "results/smoke"),
                    cmd == "--full");
                return 0;
            }
            std::cerr << "Usage: WAStarResearch [--review [folder] | --review-smoke [folder] | --self-test | "
                         "--smoke [folder] | --full [folder]]\n";
            return 2;
        }
        std::cout << "WAStarResearch / NPC pathfinding benchmark\n1. Self-test (BFS oracle)\n2. Smoke "
                     "(64x80, 36 batches; NOT article data)\n3. Full (648 batches, 37,800 requests) / "
                     "resume\n4. Quick test of all five modes (10 batches)\n5. Reviewer experiments (120 "
                     "batches, 3450 requests)\n0. Exit\nChoice: ";
        int c = 0;
        std::cin >> c;
        if (c == 1)
            self_test();
        else if (c == 2 || c == 3)
            run(exe, c == 2 ? "results/smoke" : "results/full", c == 3);
        else if (c == 4 || c == 5)
            review::run_suite(exe, c == 4 ? "results/quick_default" : "results/review_default", c == 4);
        else if (c != 0)
            return 2;
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "ERROR: " << e.what() << '\n';
        return 1;
    }
}

#ifdef _WIN32
int wmain(int argc, wchar_t **argv) {
    std::vector<string> args;
    for (int i = 0; i < argc; ++i)
        args.push_back(fs::path(argv[i]).u8string());
    std::vector<char *> ptr;
    for (auto &a : args)
        ptr.push_back(a.data());
    return app_main(argc, ptr.data());
}
#else
int main(int argc, char **argv) {
    return app_main(argc, argv);
}
#endif
