#pragma once
#include "instrumented.hpp"
#include <deque>
namespace review {
struct Input {
    string name;
    int w, h, seed;
    string grid_hash, req_hash;
};
struct Trial {
    string group, map, mode;
    int n, quantum, rep;
};
#include "plan.hpp"
const Input tiny = {"64x80_s1945", 64, 80, 1945, "", ""};
const Input &spec(const string &key) {
    if (key == tiny.name)
        return tiny;
    for (const auto &x : maps)
        if (x.name == key)
            return x;
    throw std::runtime_error("Unknown workload");
}
std::vector<Trial> schedule(bool quick) {
    if (!quick)
        return {std::begin(trials), std::end(trials)};
    std::vector<Trial> jobs;
    for (string mode : {"S", "P", "N", "Q", "QN"})
        jobs.push_back({"synthetic", tiny.name, mode, 25, 32, 1});
    for (int cap : {8, 32, 128})
        jobs.push_back({"sensitivity", tiny.name, "P", 25, cap, 4});
    for (string mode : {"S", "P"})
        jobs.push_back({"plain", tiny.name, mode, 25, 32, 1});
    return jobs;
}
string key(const Trial &t) {
    return t.group + "_" + t.map + "_" + t.mode + "_n" + std::to_string(t.n) + "_q" +
           std::to_string(t.quantum) + "_r" + std::to_string(t.rep);
}
// Independent BFS on raw map bytes. No reuse of the search queue, heuristic or Grid::neighbors.
int oracle(const std::vector<uint8_t> &cells, int w, int s, int t) {
    std::vector<int> dist(cells.size(), -1);
    dist[s] = 0;
    std::deque<int> open{s};
    while (!open.empty() && dist[t] < 0) {
        int u = open.front();
        open.pop_front();
        for (int delta : {-w, w, -1, 1}) {
            int v = u + delta;
            if (v < 0 || v >= int(cells.size()) || std::abs(u % w - v % w) > 1 || cells[v] || dist[v] != -1)
                continue;
            dist[v] = dist[u] + 1;
            open.push_back(v);
        }
    }
    return dist[t];
}
void check_hash(const fs::path &d, const Input &a) {
    if (!a.grid_hash.empty())
        require(read_text(d / "map_hash.txt") == a.grid_hash &&
                    read_text(d / "requests_hash.txt") == a.req_hash,
                "Incorrect input hashes for " + a.name);
}
void prepare_set(const fs::path &project, const fs::path &d, const Input &x) {
    fs::create_directories(d);
    if (x.name == tiny.name) {
        prepare(d, x.w, x.h, x.seed);
        fs::remove(d / "DONE");
    } else {
        auto inputs = project / "config" / "inputs" / x.name;
        for (auto file : {"map_meta.csv", "map_hash.txt", "requests_hash.txt", "requests.csv"})
            save_text(d / file, read_text(inputs / file));
        check_hash(d, x);
        Grid g(x.w, x.h);
        if (x.w >= 1200) {
            std::mt19937 rng(x.seed);
            for (auto &v : g.blocked)
                v = uint64_t(rng()) * 100 < (uint64_t{1} << 32) * protocol::obstacle;
        } else {
            std::ifstream f(project / "assets" / (x.name + ".map"));
            string tag, type;
            int h = 0, w = 0;
            f >> tag >> type >> tag >> h >> tag >> w >> tag;
            require(f && tag == "map" && w == x.w && h == x.h,
                    "Missing or incorrect " + x.name + ".map. Run GetMaps.bat.");
            for (auto &v : g.blocked) {
                char c = 0;
                f >> c;
                require(bool(f), "Truncated map");
                v = (c != '.');
            }
        }
        require(hexhash(g) == x.grid_hash, "Grid hash mismatch for " + x.name);
        auto m = output(d / "map.bin");
        m.write(reinterpret_cast<char *>(g.blocked.data()), g.size());
        finish(m);
    }
    Grid g = load_map(d, x.w, x.h);
    auto r = load_reqs(d, g);
    auto bfslog = output(d / "bfs.csv");
    bfslog << "map,npc_id,reference,bfs\n";
    int limit = x.w < 1200 ? 100 : 25;
    for (int i = 0; i < limit; ++i) {
        auto &u = r[i];
        int optimal = oracle(g.blocked, x.w, u.start, u.goal);
        require(optimal == u.opt, "BFS reference mismatch: " + x.name + " request " + std::to_string(i + 1));
        bfslog << x.name << ',' << u.id << ',' << u.opt << ',' << optimal << '\n';
        if ((i + 1) % 5 == 0 && x.w >= 1200)
            std::cout << "  BFS " << i + 1 << '/' << limit << std::endl;
    }
    finish(bfslog);
    save_text(d / "DONE", bytes_hash(read_text(d / "bfs.csv")));
}
void measure(const fs::path &root, const Trial &t) {
    const auto &x = spec(t.map);
    auto name = key(t);
    auto out = root / "batches" / name;
    fs::create_directories(out);
    auto dir = root / "inputs" / t.map;
    check_hash(dir, x);
    auto m = load_map(dir, x.w, x.h);
    auto a = load_reqs(dir, m);
    auto base = memory();
    bool par = t.mode == "P", plain = t.group == "plain", freeze = t.mode == "N" || t.mode == "QN";
    int count = t.mode[0] == 'Q' ? P : 1;
    std::vector<std::unique_ptr<ControlSerial>> serial;
    std::unique_ptr<Serial> original;
    std::unique_ptr<Parallel> unprofiled;
    std::unique_ptr<Profiled> pool;
    if (par && plain)
        unprofiled = std::make_unique<Parallel>(m);
    else if (par) {
        pool = std::make_unique<Profiled>(m);
        pool->quantum = t.quantum;
    } else if (plain)
        original = std::make_unique<Serial>(m);
    else
        for (int j = 0; j < count; j++)
            serial.emplace_back(new ControlSerial(m, freeze));
    std::vector<Recorded> result(t.n);
    std::atomic<int> cursor{0}, ready{0};
    std::mutex gate;
    std::condition_variable go;
    bool started = false, cancel = false;
    std::vector<std::thread> threads;
    Clock::time_point t0, t1;
    std::vector<int> ids(t.n);
    std::array<std::exception_ptr, P> errors{};
    auto run = [&](int j) {
        try {
            if (count > 1) {
                std::unique_lock<std::mutex> guard(gate);
                ++ready;
                go.wait(guard, [&] { return started; });
                if (cancel)
                    return;
            }
            for (;;) {
                int k = cursor++;
                if (k >= t.n)
                    break;
                auto &u = a[k];
                auto start = Clock::now();
                auto r = pool         ? pool->search(u.start, u.goal, 12)
                         : unprofiled ? unprofiled->search(u.start, u.goal, 12)
                         : original   ? original->search(u.start, u.goal, 12)
                                      : serial[j]->search(u.start, u.goal, 12);
                auto end = Clock::now();
                bool valid = validate(m, r, u.start, u.goal, u.opt, 12);
                require(valid && (!freeze || r.counts.reexpanded == 0), "Invalid path or expansion count");
                ids[k] = j;
                result[k] = {std::move(r), ms(start - t0), ms(end - t0), valid};
            }
        } catch (...) {
            errors[j] = std::current_exception();
        }
    };
    Memory pre{};
    auto release = [&](bool abort) {
        {
            std::lock_guard<std::mutex> guard(gate);
            t0 = Clock::now();
            cancel = abort;
            started = true;
        }
        go.notify_all();
        for (auto &worker : threads)
            if (worker.joinable())
                worker.join();
    };
    if (count > 1) {
        try {
            for (int j = 0; j < count; j++)
                threads.emplace_back(run, j);
            while (ready < count)
                std::this_thread::yield();
            pre = memory();
        } catch (...) {
            release(true);
            throw;
        }
        release(false);
    } else {
        pre = memory();
        t0 = Clock::now();
        run(0);
    }
    t1 = Clock::now();
    auto post = memory();
    for (auto e : errors)
        if (e)
            std::rethrow_exception(e);
    auto q = output(out / "requests.csv");
    q << "job,id,thread,wait_ms,latency_ms,search_ms,optimal,cost,expanded,reexpanded,messages,rounds,valid,"
         "distance_class,start_x,start_y,goal_x,goal_y,unique_expanded,open_pushes,incumbent_cost\n";
    auto path = output(out / "paths.csv");
    path << "batch_id,npc_id,start_x,start_y,steps_NESW\n";
    uint64_t messages = 0, rounds = 0, exp = 0, reexp = 0, candidates = 0;
    double excess = 0, wait = 0, search = 0;
    std::vector<double> latency;
    for (int k = 0; k < t.n; k++) {
        auto &rec = result[k];
        auto &r = rec.r;
        auto &c = r.counts;
        auto &u = a[k];
        messages += c.messages;
        rounds += c.rounds;
        exp += c.expanded;
        reexp += c.reexpanded;
        excess += 100. * (r.cost - u.opt) / u.opt;
        wait += rec.start;
        search += rec.finish - rec.start;
        latency.push_back(rec.finish);
        q << name << ',' << k + 1 << ',' << ids[k] << ',' << rec.start << ',' << rec.finish << ','
          << rec.finish - rec.start << ',' << u.opt << ',' << r.cost << ',' << c.expanded << ','
          << c.reexpanded << ',' << c.messages << ',' << c.rounds << ',' << rec.valid << ','
          << cat(u.category) << ',' << u.start % m.w << ',' << u.start / m.w << ',' << u.goal % m.w << ','
          << u.goal / m.w << ',' << c.unique << ',' << c.pushes << ',' << r.incumbent << '\n';
        path << name << ',' << k + 1 << ',' << u.start % m.w << ',' << u.start / m.w << ',';
        for (size_t z = 1; z < r.path.size(); ++z) {
            int diff = r.path[z] - r.path[z - 1];
            path << (diff == -m.w ? 'N' : diff == m.w ? 'S' : diff == 1 ? 'E' : 'W');
        }
        path << '\n';
    }
    finish(q);
    finish(path);
    if (pool) {
        auto w = output(out / "workers.csv");
        w << "job,worker,candidates,expanded,empty_rounds,barrier_ms,gap_ms,empty_ms,round_ms,idle_ms\n";
        for (int j = 0; j < P; j++) {
            auto &z = pool->stats[j];
            candidates += z.candidates;
            w << name << ',' << j << ',' << z.candidates << ',' << z.expanded << ',' << z.empty << ','
              << z.barrier << ',' << z.gap << ',' << z.idle << ',' << z.work << ',' << z.idle + z.gap << '\n';
        }
        finish(w);
    }
    auto b = output(out / "batch.csv");
    b << "job,map,mode,n,wt,quantum,ms,base_bytes,pre_bytes,post_bytes,peak_bytes,rep,set,expanded,"
         "reexpanded,excess,wait_ms,search_ms,latency_ms,rounds,messages,p95,peak_MiB,above_map_MiB,share,"
         "map_hash,requests_hash,candidates,throughput_rps\n";
    b << name << ',' << t.map << ',' << t.mode << ',' << t.n << ",1.2," << t.quantum << ',' << ms(t1 - t0)
      << ',' << base.rss << ',' << pre.rss << ',' << post.rss << ',' << post.peak << ',' << t.rep << ','
      << t.group << ',' << double(exp) / t.n << ',' << double(reexp) / t.n << ',' << excess / t.n << ','
      << wait / t.n << ',' << search / t.n << ',' << (wait + search) / t.n << ',' << rounds << ',' << messages
      << ',' << quantile(latency, .95) << ',' << post.peak / 1048576. << ','
      << (double(post.peak) - base.rss) / 1048576. << ',';
    if (candidates)
        b << 100. * messages / candidates;
    b << ',' << read_text(dir / "map_hash.txt") << ',' << read_text(dir / "requests_hash.txt") << ','
      << candidates << ',' << 1000. * t.n / ms(t1 - t0) << '\n';
    finish(b);
    std::ostringstream manifest;
    for (auto file : {"batch.csv", "requests.csv", "paths.csv", "workers.csv"})
        if (string(file) != "workers.csv" || pool)
            manifest << bytes_hash(read_text(out / file)) << " " << file << "\n";
    save_text(out / "DONE.tmp", manifest.str());
    fs::rename(out / "DONE.tmp", out / "DONE");
}
void combine(const std::vector<fs::path> &sources, const fs::path &target) {
    if (sources.empty())
        return;
    auto tmp = target;
    tmp += ".tmp";
    auto f = output(tmp);
    string header;
    for (auto &src : sources) {
        std::ifstream in(src, std::ios::binary);
        string h;
        require(bool(std::getline(in, h)), "Missing data " + src.u8string());
        if (header.empty()) {
            header = h;
            f << h << '\n';
        }
        require(h == header, "Mixed CSV layouts");
        f << in.rdbuf();
    }
    finish(f);
    if (fs::exists(target))
        fs::remove(target);
    fs::rename(tmp, target);
}
void run_suite(const fs::path &exe, const fs::path &root, bool quick) {
    auto project = protocol::project_root(exe);
    protocol::verify(project / "config" / "proposal.ini");
    fs::create_directories(root);
    auto jobs = schedule(quick);
    std::ostringstream plan;
    plan << "order,batch_id,width,height,seed,repeat,weight,mode,npc_count,map,set,quantum\n";
    int i = 0;
    for (auto &t : jobs) {
        auto &x = spec(t.map);
        plan << ++i << ',' << key(t) << ',' << x.w << ',' << x.h << ',' << x.seed << ',' << t.rep << ",1.2,"
             << t.mode << ',' << t.n << ',' << t.map << ',' << t.group << ',' << t.quantum << '\n';
    }
    auto profile = quick ? "REVIEW_SMOKE_NOT_ARTICLE_DATA\n" : "REVIEW\n";
    if (fs::exists(root / "plan.csv")) {
        require(read_text(root / "plan.csv") == plan.str() && read_text(root / "profile.txt") == profile,
                "Profile differs. Use a new run name.");
        require(read_text(root / "environment.txt") == env_info(exe),
                "Machine or build changed. Use a new run name.");
    } else {
        require(!fs::exists(root / "batches"), "Existing run lacks a plan. Use a new folder.");
        save_text(root / "environment.txt", env_info(exe));
        save_text(root / "profile.txt", profile);
        save_text(root / "plan.csv", plan.str());
    }
    auto stop = [&] { return fs::exists(root / "STOP_REQUESTED"); };
    auto completed = [&](const Trial &t) {
        auto d = root / "batches" / key(t);
        if (!fs::exists(d / "DONE"))
            return false;
        std::ostringstream manifest;
        for (auto file : {"batch.csv", "requests.csv", "paths.csv", "workers.csv"})
            if (string(file) != "workers.csv" || (t.mode == "P" && t.group != "plain"))
                manifest << bytes_hash(read_text(d / file)) << " " << file << "\n";
        require(read_text(d / "DONE") == manifest.str(), "Saved batch failed integrity check: " + key(t));
        return true;
    };
    int count = 0;
    for (const auto &t : jobs)
        if (completed(t))
            ++count;
    auto progress = [&] { std::cout << "PROGRESS " << count << " " << jobs.size() << std::endl; };
    progress();
    require(child(exe, {"--self-test"}) == 0, "Self-test failed");
    std::vector<Input> inputs =
        quick ? std::vector<Input>{tiny} : std::vector<Input>(std::begin(maps), std::end(maps));
    for (auto &x : inputs)
        if (x.w < 1200 && !quick && !fs::exists(root / "inputs" / x.name / "DONE"))
            require(fs::exists(project / "assets" / (x.name + ".map")),
                    "Run GetMaps.bat once before starting the review suite.");
    std::vector<fs::path> bfsfiles;
    for (auto &x : inputs) {
        if (stop())
            break;
        auto d = root / "inputs" / x.name;
        if (!fs::exists(d / "DONE")) {
            std::cout << "Checking input and independent BFS: " << x.name << std::endl;
            require(child(exe, {"--review-input", d.u8string(), x.name}) == 0,
                    "Input preparation failed for " + x.name);
        }
        check_hash(d, x);
        require(read_text(d / "DONE") == bytes_hash(read_text(d / "bfs.csv")), "BFS validation log changed");
        auto grid = load_map(d, x.w, x.h);
        load_reqs(d, grid);
        bfsfiles.push_back(d / "bfs.csv");
    }
    combine(bfsfiles, root / "bfs.csv");
    bool failed = false;
    for (size_t j = 0; j < jobs.size() && !stop(); ++j) {
        auto &t = jobs[j];
        if (completed(t))
            continue;
        std::cout << '[' << j + 1 << '/' << jobs.size() << "] " << key(t) << std::endl;
        if (child(exe, {"--review-batch", root.u8string(), quick ? "1" : "0", std::to_string(j)}) != 0) {
            failed = true;
            break;
        }
        require(completed(t), "Batch not committed");
        ++count;
        progress();
    }
    std::vector<fs::path> b, q, w;
    for (auto &t : jobs)
        if (completed(t)) {
            auto d = root / "batches" / key(t);
            b.push_back(d / "batch.csv");
            q.push_back(d / "requests.csv");
            if (t.mode == "P" && t.group != "plain")
                w.push_back(d / "workers.csv");
        }
    combine(b, root / "raw_batches.csv");
    combine(q, root / "raw_requests.csv");
    combine(w, root / "raw_workers.csv");
    require(!failed, "Incomplete run. Check the error above, then resume.");
    std::cout << (count == int(jobs.size()) ? "COMPLETE" : "STOPPED") << " " << root.u8string() << std::endl;
}
bool dispatch(int argc, char **argv, const fs::path &exe) {
    string cmd = argv[1];
    if (cmd == "--review-input" && argc == 4) {
        prepare_set(protocol::project_root(exe), fs::u8path(argv[2]), spec(argv[3]));
        return true;
    }
    if (cmd == "--review-batch" && argc == 5) {
        measure(fs::u8path(argv[2]), schedule(string(argv[3]) == "1").at(std::stoul(argv[4])));
        return true;
    }
    if ((cmd == "--review" || cmd == "--review-smoke") && argc <= 3) {
        bool q = cmd == "--review-smoke";
        run_suite(exe,
                  argc == 3 ? fs::u8path(argv[2])
                            : fs::path(q ? "results/quick_default" : "results/review_default"),
                  q);
        return true;
    }
    return false;
}
} // namespace review
