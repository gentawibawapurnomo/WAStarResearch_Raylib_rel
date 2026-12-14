#pragma once
#include "protocol.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <limits>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <thread>
#include <vector>

namespace wa {
constexpr int INF = std::numeric_limits<int>::max() / 4;
constexpr int P = protocol::workers, QUANTUM = protocol::quantum;
struct Grid {
    int w, h;
    std::vector<uint8_t> blocked;
    Grid(int w_, int h_) : w(w_), h(h_), blocked(static_cast<size_t>(w_) * h_) {}
    int size() const { return w * h; }
    int manhattan(int a, int b) const { return std::abs(a % w - b % w) + std::abs(a / w - b / w); }
    bool free(int a) const { return a >= 0 && a < size() && !blocked[a]; }
    template <class F> void neighbors(int id, F f) const {
        int x = id % w, y = id / w;
        if (x + 1 < w && !blocked[id + 1])
            f(id + 1);
        if (x > 0 && !blocked[id - 1])
            f(id - 1);
        if (y + 1 < h && !blocked[id + w])
            f(id + w);
        if (y > 0 && !blocked[id - w])
            f(id - w);
    }
};
struct Counts {
    uint64_t expanded = 0, unique = 0, reexpanded = 0, pushes = 0, messages = 0, rounds = 0;
};
struct Result {
    bool found = false;
    int cost = -1, incumbent = -1;
    std::vector<int> path;
    Counts counts;
    std::array<uint64_t, P> worker_expanded{};
};
struct Entry {
    int id, g;
    int64_t key;
};
struct Worse {
    bool operator()(const Entry &a, const Entry &b) const {
        if (a.key != b.key)
            return a.key > b.key;
        if (a.g != b.g)
            return a.g < b.g; // larger g breaks ties
        return a.id > b.id;
    }
};
using Heap = std::priority_queue<Entry, std::vector<Entry>, Worse>;
struct Candidate {
    int id, g, parent;
};
struct State {
    std::vector<int> g, parent, expanded_g;
    explicit State(int n) : g(n, INF), parent(n, -1), expanded_g(n, INF) {}
};
struct Local {
    Heap open, lower;
    std::vector<int> touched;
    Counts c;
    int incumbent = INF, lower_bound = INF;
    std::vector<Candidate> inbox;
    std::array<std::vector<Candidate>, P> out;
    void reset(State &s) {
        for (int id : touched) {
            s.g[id] = INF;
            s.parent[id] = -1;
            s.expanded_g[id] = INF;
        }
        touched.clear();
        open = Heap{};
        lower = Heap{};
        c = {};
        incumbent = lower_bound = INF;
        inbox.clear();
        for (auto &v : out)
            v.clear();
    }
};
inline bool live(const State &s, const Entry &e) {
    return s.g[e.id] == e.g && s.expanded_g[e.id] != e.g;
}
inline void clean(Heap &q, const State &s) {
    while (!q.empty() && !live(s, q.top()))
        q.pop();
}
inline void relax(const Grid &m, State &s, Local &l, Candidate a, int goal, int weight10, bool parallel) {
    if (a.g >= s.g[a.id])
        return;
    if (s.g[a.id] == INF)
        l.touched.push_back(a.id);
    s.g[a.id] = a.g;
    s.parent[a.id] = a.parent;
    const int h = m.manhattan(a.id, goal);
    l.open.push({a.id, a.g, 10LL * a.g + static_cast<int64_t>(weight10) * h});
    if (parallel)
        l.lower.push({a.id, a.g, static_cast<int64_t>(a.g) + h});
    ++l.c.pushes;
}
inline void mark(State &s, Local &l, Entry e) {
    ++l.c.expanded;
    if (s.expanded_g[e.id] == INF)
        ++l.c.unique;
    else
        ++l.c.reexpanded;
    s.expanded_g[e.id] = e.g;
}
inline Result reconstruct(const Grid &m, const State &s, int start, int goal, int incumbent) {
    Result r;
    if (incumbent == INF)
        return r;
    int id = goal;
    for (int i = 0; i < m.size(); ++i) {
        if (!m.free(id))
            throw std::runtime_error("invalid parent chain");
        r.path.push_back(id);
        if (id == start)
            break;
        int p = s.parent[id];
        if (!m.free(p) || m.manhattan(p, id) != 1 || s.g[p] >= s.g[id])
            throw std::runtime_error("invalid parent edge");
        id = p;
    }
    if (r.path.back() != start)
        throw std::runtime_error("parent cycle");
    std::reverse(r.path.begin(), r.path.end());
    r.found = true;
    r.cost = static_cast<int>(r.path.size()) - 1;
    r.incumbent = incumbent;
    if (r.cost > incumbent)
        throw std::runtime_error("cost exceeds incumbent");
    return r;
}
class Serial {
    const Grid &m;
    State s;
    Local l;

  public:
    explicit Serial(const Grid &grid) : m(grid), s(grid.size()) {}
    Result search(int start, int goal, int wt) {
        if (!m.free(start) || !m.free(goal))
            return {};
        relax(m, s, l, {start, 0, -1}, goal, wt, false);
        int incumbent = INF;
        while (true) {
            clean(l.open, s);
            if (l.open.empty())
                break;
            auto e = l.open.top();
            l.open.pop();
            mark(s, l, e);
            if (e.id == goal) {
                incumbent = e.g;
                break;
            }
            m.neighbors(e.id, [&](int n) { relax(m, s, l, {n, e.g + 1, e.id}, goal, wt, false); });
        }
        Result r = reconstruct(m, s, start, goal, incumbent);
        r.counts = l.c;
        r.worker_expanded[0] = l.c.expanded;
        l.reset(s);
        return r;
    }
};
// Bulk-synchronous owner-based weighted best-first search. Only owner writes its state.
// A round expands up to QUANTUM nodes/worker; all messages are delivered before next round.
// At the barrier, lower bound includes valid OPEN entries AND all outgoing messages.
class Parallel {
    const Grid &m;
    State s;
    std::array<Local, P> locals;
    std::array<std::thread, P> threads;
    std::mutex mu;
    std::condition_variable cv, done;
    bool stop = false;
    uint64_t epoch = 0;
    int finished = 0, goal = 0, wt = 10;
    std::exception_ptr error;
    void round(int i) {
        Local &l = locals[i];
        for (auto &v : l.out)
            v.clear();
        for (auto a : l.inbox)
            relax(m, s, l, a, goal, wt, true);
        l.inbox.clear();
        for (int k = 0; k < QUANTUM; ++k) {
            clean(l.open, s);
            if (l.open.empty())
                break;
            auto e = l.open.top();
            l.open.pop();
            mark(s, l, e);
            if (e.id == goal) {
                l.incumbent = std::min(l.incumbent, e.g);
                continue;
            }
            m.neighbors(e.id, [&](int n) {
                Candidate a{n, e.g + 1, e.id};
                int owner = n % P;
                if (owner == i)
                    relax(m, s, l, a, goal, wt, true);
                else {
                    l.out[owner].push_back(a);
                    ++l.c.messages;
                }
            });
        }
        clean(l.lower, s);
        l.lower_bound = l.lower.empty() ? INF : static_cast<int>(l.lower.top().key);
    }
    void worker(int i) {
        uint64_t seen = 0;
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(mu);
                cv.wait(lock, [&] { return stop || epoch != seen; });
                if (stop)
                    return;
                seen = epoch;
            }
            std::exception_ptr e;
            try {
                round(i);
            } catch (...) {
                e = std::current_exception();
            }
            {
                std::lock_guard<std::mutex> lock(mu);
                if (e && !error)
                    error = e;
                if (++finished == P)
                    done.notify_one();
            }
        }
    }
    void shutdown() {
        {
            std::lock_guard<std::mutex> lock(mu);
            stop = true;
        }
        cv.notify_all();
        for (auto &t : threads)
            if (t.joinable())
                t.join();
    }
    void dispatch() {
        std::unique_lock<std::mutex> lock(mu);
        finished = 0;
        ++epoch;
        cv.notify_all();
        done.wait(lock, [&] { return finished == P; });
        if (error)
            std::rethrow_exception(error);
    }

  public:
    explicit Parallel(const Grid &grid) : m(grid), s(grid.size()) {
        try {
            for (int i = 0; i < P; ++i)
                threads[i] = std::thread([this, i] { worker(i); });
        } catch (...) {
            shutdown();
            throw;
        }
    }
    ~Parallel() { shutdown(); }
    Parallel(const Parallel &) = delete;
    Parallel &operator=(const Parallel &) = delete;
    Result search(int start, int target, int weight10) {
        if (!m.free(start) || !m.free(target))
            return {};
        goal = target;
        wt = weight10;
        locals[start % P].inbox.push_back({start, 0, -1});
        int incumbent = INF;
        uint64_t rounds = 0;
        for (;;) {
            dispatch();
            ++rounds;
            int lb = INF;
            for (auto &l : locals) {
                incumbent = std::min(incumbent, l.incumbent);
                lb = std::min(lb, l.lower_bound);
                for (auto &q : l.out)
                    for (auto a : q)
                        lb = std::min(lb, a.g + m.manhattan(a.id, goal));
            }
            // All workers quiescent, no unaccounted messages. Integer exact bound.
            if (lb == INF || (incumbent != INF && 10LL * incumbent <= static_cast<int64_t>(wt) * lb))
                break;
            for (auto &l : locals)
                for (int j = 0; j < P; ++j) {
                    auto &dest = locals[j].inbox;
                    auto &src = l.out[j];
                    dest.insert(dest.end(), src.begin(), src.end());
                }
        }
        Result r = reconstruct(m, s, start, goal, incumbent);
        r.counts.rounds = rounds;
        for (int i = 0; i < P; ++i) {
            auto &l = locals[i];
            r.worker_expanded[i] = l.c.expanded;
            r.counts.expanded += l.c.expanded;
            r.counts.unique += l.c.unique;
            r.counts.reexpanded += l.c.reexpanded;
            r.counts.pushes += l.c.pushes;
            r.counts.messages += l.c.messages;
            l.reset(s);
        }
        return r;
    }
};
inline int bfs(const Grid &m, int start, int goal) {
    if (!m.free(start) || !m.free(goal))
        return -1;
    std::vector<int> d(m.size(), -1), q{start};
    d[start] = 0;
    for (size_t i = 0; i < q.size(); ++i) {
        int a = q[i];
        if (a == goal)
            return d[a];
        m.neighbors(a, [&](int n) {
            if (d[n] < 0) {
                d[n] = d[a] + 1;
                q.push_back(n);
            }
        });
    }
    return -1;
}
inline bool validate(const Grid &m, const Result &r, int start, int goal, int opt, int wt) {
    if (!r.found)
        return opt < 0 && r.path.empty();
    if (opt < 0 || r.path.empty() || r.path.front() != start || r.path.back() != goal ||
        r.cost != static_cast<int>(r.path.size()) - 1 || r.cost < opt ||
        10LL * r.cost > static_cast<int64_t>(wt) * opt)
        return false;
    for (size_t i = 0; i < r.path.size(); ++i)
        if (!m.free(r.path[i]) || (i && m.manhattan(r.path[i - 1], r.path[i]) != 1))
            return false;
    return r.counts.expanded == r.counts.unique + r.counts.reexpanded;
}
} // namespace wa
