#pragma once
#include "search.hpp"
#include <chrono>
// Follows the supplementary protocol. The uninstrumented S/P path remains in search.hpp.
namespace wa {
class ControlSerial {
    bool freeze;
    const Grid &m;
    State s;
    Local l;

  public:
    explicit ControlSerial(const Grid &grid, bool freeze_ = false)
        : freeze(freeze_), m(grid), s(grid.size()) {}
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
            m.neighbors(e.id, [&](int n) {
                if (freeze && s.expanded_g[n] != INF)
                    return;
                relax(m, s, l, {n, e.g + 1, e.id}, goal, wt, false);
            });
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
using Time = std::chrono::steady_clock;
struct alignas(64) Stat {
    uint64_t candidates = 0, empty = 0, expanded = 0;
    double barrier = 0, gap = 0, idle = 0, work = 0;
    Time::time_point begin, end;
};
class Profiled {
  public:
    std::array<Stat, P> stats{};
    int quantum = 32;

  private:
    Time::time_point last;
    static double dt(Time::time_point a, Time::time_point b) {
        return std::chrono::duration<double, std::milli>(a - b).count();
    }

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
        for (int k = 0; k < quantum; ++k) {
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
                ++stats[i].candidates;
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
            auto &z = stats[i];
            z.begin = Time::now();
            auto before = locals[i].c.expanded;
            std::exception_ptr e;
            try {
                round(i);
            } catch (...) {
                e = std::current_exception();
            }
            z.end = Time::now();
            auto diff = locals[i].c.expanded - before;
            z.expanded += diff;
            if (!diff) {
                ++z.empty;
                z.idle += dt(z.end, z.begin);
            }
            z.work += dt(z.end, z.begin);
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
    explicit Profiled(const Grid &grid) : m(grid), s(grid.size()) {
        try {
            for (int i = 0; i < P; ++i)
                threads[i] = std::thread([this, i] { worker(i); });
        } catch (...) {
            shutdown();
            throw;
        }
    }
    ~Profiled() { shutdown(); }
    Profiled(const Profiled &) = delete;
    Profiled &operator=(const Profiled &) = delete;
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
            auto latest = stats[0].end;
            for (auto &z : stats)
                latest = std::max(latest, z.end);
            for (auto &z : stats) {
                z.barrier += dt(latest, z.end);
                if (rounds)
                    z.gap += dt(z.begin, last);
            }
            last = latest;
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
} // namespace wa
