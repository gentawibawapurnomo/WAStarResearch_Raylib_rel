#include "raylib.h"
#include "protocol.hpp"
#include "process.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <vector>
namespace fs = std::filesystem;
using std::string;
static constexpr Color BG{12, 18, 29, 255}, PANEL{21, 30, 45, 255}, EDGE{41, 56, 75, 255},
    INK{235, 242, 250, 255}, MUTED{155, 174, 197, 255}, ACCENT{90, 224, 191, 255}, BLUEC{126, 167, 255, 255},
    AMBER{255, 190, 103, 255}, REDC{255, 126, 138, 255}, DARK{13, 29, 32, 255};
static Font font;
static bool customFont = false;
static Vector2 mouse{};
static bool clicked = false;
static float scaleUI = 1;
static Color mix(Color a, Color b, float t) {
    return {static_cast<unsigned char>(a.r + (b.r - a.r) * t),
            static_cast<unsigned char>(a.g + (b.g - a.g) * t),
            static_cast<unsigned char>(a.b + (b.b - a.b) * t), 255};
}
static void box(Rectangle r, Color fill, Color stroke = EDGE) {
    DrawRectangleRounded(r, .12f, 8, fill);
    DrawRectangleRoundedLinesEx(r, .12f, 8, 1, stroke);
}
static void text(const string &s, float x, float y, float z = 16, Color c = INK) {
    DrawTextEx(font, s.c_str(), {x, y}, z, 0.5f, c);
}
static float tw(const string &s, float z) {
    return MeasureTextEx(font, s.c_str(), z, .5f).x;
}
static string clip(string s, float width, float z) {
    if (width <= 0)
        return {};
    if (tw(s, z) <= width)
        return s;
    while (!s.empty() && tw(s + "...", z) > width)
        s.pop_back();
    return s + "...";
}
static bool button(Rectangle r, const string &label, bool enabled = true, bool primary = false) {
    bool hover = enabled && CheckCollisionPointRec(mouse, r);
    Color fill = primary ? ACCENT : PANEL;
    Color fg = primary ? DARK : INK;
    if (!enabled) {
        fill = mix(BG, PANEL, .65f);
        fg = MUTED;
    } else if (hover)
        fill = mix(fill, primary ? WHITE : BLUEC, .16f);
    box(r, fill, enabled ? (primary ? ACCENT : EDGE) : EDGE);
    text(clip(label, r.width - 12, 15), r.x + (r.width - std::min(tw(label, 15), r.width - 12)) / 2,
         r.y + (r.height - 17) / 2, 15, fg);
    return hover && clicked;
}
static void label(const string &s, float x, float y, Color c = MUTED) {
    text(s, x, y, 13, c);
}
static string read(const fs::path &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f)
        return {};
    return string(std::istreambuf_iterator<char>(f), {});
}
static string tail(const fs::path &p) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (!f)
        return {};
    auto n = f.tellg();
    if (n < 0)
        return {};
    auto off = std::max<std::streamoff>(0, static_cast<std::streamoff>(n) - 32768);
    f.seekg(off);
    string s(std::istreambuf_iterator<char>(f), {});
    if (off) {
        auto k = s.find('\n');
        if (k != string::npos)
            s.erase(0, k + 1);
    }
    return s;
}
static std::vector<string> lines(const string &s) {
    std::istringstream in(s);
    std::vector<string> v;
    string l;
    while (std::getline(in, l)) {
        if (!l.empty() && l.back() == '\r')
            l.pop_back();
        if (!l.empty())
            v.push_back(l);
    }
    return v;
}
static std::vector<string> fields(const string &s) {
    std::istringstream in(s);
    std::vector<string> a;
    string f;
    while (std::getline(in, f, ','))
        a.push_back(f);
    return a;
}
static string fixed(double v, int n = 1) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(n) << v;
    return o.str();
}
static bool valid_name(const string &s) {
    return !s.empty() && s.size() <= 32 &&
           std::all_of(s.begin(), s.end(),
                       [](unsigned char c) {
                           return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                  (c >= '0' && c <= '9') || c == '_' || c == '-';
                       }) &&
           s != "CON" && s != "NUL";
}
struct Viewer {
    std::vector<std::vector<string>> jobs, routes;
    std::vector<unsigned char> cells;
    std::vector<Vector2> points;
    int index = 0, npc = 0, w = 0, h = 0, sx = 0, sy = 0;
    string loadedMap, detail;
    void reset() {
        jobs.clear();
        routes.clear();
        cells.clear();
        points.clear();
        index = npc = w = h = sx = sy = 0;
        loadedMap.clear();
        detail.clear();
    }
    void load_jobs(const fs::path &out) {
        reset();
        auto l = lines(read(out / "plan.csv"));
        for (size_t i = 1; i < l.size(); ++i) {
            auto f = fields(l[i]);
            if ((f.size() == 9 || f.size() == 12) && fs::exists(out / "batches" / f[1] / "DONE"))
                jobs.push_back(f);
        }
        if (!jobs.empty())
            load_batch(out);
    }
    void load_batch(const fs::path &out) {
        if (jobs.empty())
            return;
        auto j = jobs.at(index);
        w = std::stoi(j[2]);
        h = std::stoi(j[3]);
        if (w < 1 || h < 1 || w > 5000 || h > 5000)
            throw std::runtime_error("Unexpected grid dimensions");
        string id = j.size() == 12 ? j[9] : j[2] + "x" + j[3] + "_s" + j[4];
        if (id != loadedMap) {
            auto path = out / "inputs" / id / "map.bin";
            auto b = read(path);
            if (b.size() != size_t(w) * h)
                throw std::runtime_error("Map missing or invalid size");
            sx = std::min(100, w);
            sy = std::min(100, h);
            cells.resize(sx * sy);
            for (int y = 0; y < sy; ++y)
                for (int x = 0; x < sx; ++x) {
                    int x0 = x * w / sx, x1 = (x + 1) * w / sx, y0 = y * h / sy, y1 = (y + 1) * h / sy,
                        blocked = 0;
                    for (int yy = y0; yy < y1; ++yy)
                        for (int xx = x0; xx < x1; ++xx)
                            blocked += b[size_t(yy) * w + xx] != 0;
                    cells[y * sx + x] = static_cast<unsigned char>(255.0 * blocked / ((x1 - x0) * (y1 - y0)));
                }
            loadedMap = id;
        }
        routes.clear();
        auto l = lines(read(out / "batches" / j[1] / "paths.csv"));
        for (size_t i = 1; i < l.size(); ++i) {
            auto f = fields(l[i]);
            if (f.size() == 5)
                routes.push_back(f);
        }
        npc = 0;
        load_route();
    }
    void load_route() {
        points.clear();
        detail = "No successful route in this batch";
        if (routes.empty())
            return;
        auto r = routes.at(npc);
        int x = std::stoi(r[2]), y = std::stoi(r[3]);
        auto add = [&] {
            if (x < 0 || x >= w || y < 0 || y >= h)
                throw std::runtime_error("Route outside grid");
            points.push_back({(x + .5f) / w, (y + .5f) / h});
        };
        add();
        size_t stride = std::max<size_t>(1, (r[4].size() + 11999) / 12000);
        for (size_t i = 0; i < r[4].size(); ++i) {
            switch (r[4][i]) {
            case 'N':
                --y;
                break;
            case 'E':
                ++x;
                break;
            case 'S':
                ++y;
                break;
            case 'W':
                --x;
                break;
            default:
                throw std::runtime_error("Invalid route encoding");
            }
            if ((i + 1) % stride == 0 || i + 1 == r[4].size())
                add();
        }
        detail = "NPC " + r[1] + "  /  cost " + std::to_string(r[4].size()) +
                 (stride > 1 ? "  /  line sampled" : "");
    }
};
struct App {
    fs::path exe, root, runner, out, log;
    Process proc;
    Viewer viewer;
    int tab = 0, done = 0, total = 648, lastCode = 0;
    int preset = 0;
    bool editing = false, stop = false, closing = false;
    string runName = "default", status = "Ready", task = "", notice;
    std::vector<string> console, check;
    double nextPoll = 0;
    int logOffset = 0;
    bool configOK = false;
    bool analysisFresh = false;
    App() {
        exe = executable_path();
        root = protocol::project_root(exe);
        runner = exe.parent_path() / "WAStarResearch";
#ifdef _WIN32
        runner += L".exe";
#endif
        refresh_config();
        select();
    }
    void refresh_config() {
        try {
            protocol::verify(root / "config" / "proposal.ini");
            configOK = true;
        } catch (const std::exception &e) {
            configOK = false;
            notice = e.what();
        }
    }
    bool review() const { return preset < 2; }
    bool quick() const { return preset == 0 || preset == 2; }
    string prefix() const { return std::array<string, 4>{"quick_", "review_", "smoke_", "full_"}[preset]; }
    string command() const {
        return std::array<string, 4>{"--review-smoke", "--review", "--smoke", "--full"}[preset];
    }
    string caption() const {
        return std::array<string, 4>{"Quick check / no research data", "Reviewer experiment",
                                     "V1 smoke / no research data", "Original factorial experiment"}[preset];
    }
    void select() {
        notice.clear();
        viewer.reset();
        out = root / "results" / (prefix() + runName);
        total = std::array<int, 4>{10, 120, 36, 648}[preset];
        log = out / "runner.log";
        status = "Ready";
        task.clear();
        stop = false;
        console.clear();
        check.clear();
        logOffset = 0;
        done = 0;
        refresh(true);
    }
    void refresh(bool scan = false) {
        if (scan) {
            done = 0;
            std::error_code e;
            auto d = out / "batches";
            if (fs::is_directory(d, e)) {
                for (const auto &v : fs::directory_iterator(d, e)) {
                    if (e)
                        break;
                    if (fs::exists(v.path() / "DONE", e))
                        ++done;
                }
            }
            auto checkfile = out / "analysis" / "CHECK_RESULTS.txt";
            auto rawfile = out / "raw_batches.csv";
            analysisFresh = fs::exists(checkfile) && fs::exists(rawfile) &&
                            fs::last_write_time(checkfile) >= fs::last_write_time(rawfile);
            check = analysisFresh ? lines(read(checkfile)) : std::vector<string>{};
        }
        console = lines(tail(log));
        if (!scan && task == "benchmark") {
            for (auto &l : console)
                if (l.rfind("PROGRESS ", 0) == 0) {
                    std::istringstream s(l.substr(9));
                    int a = 0, b = 0;
                    if (s >> a >> b && b == total && a >= 0 && a <= b)
                        done = a;
                }
        }
    }
    void start(const string &kind) {
        if (proc.active())
            return;
        refresh_config();
        if (!configOK)
            return;
        if (!valid_name(runName)) {
            notice = "Run name: 1-32 letters, digits, dash or underscore.";
            return;
        }
        if (!fs::exists(runner)) {
            notice = "Build the solution: benchmark executable missing.";
            return;
        }
        fs::create_directories(out);
        viewer.reset();
        task = kind;
        stop = false;
        closing = false;
        notice.clear();
        logOffset = 0;
        std::vector<string> args;
        fs::path program = runner;
        if (kind == "self-test") {
            log = out / "selftest.log";
            args = {"--self-test"};
        } else if (kind == "benchmark") {
            log = out / "runner.log";
            fs::remove(out / "STOP_REQUESTED");
            analysisFresh = false;
            check.clear();
            args = {command(), out.u8string()};
        } else {
            if (done == 0) {
                notice = "No completed batch to analyze.";
                return;
            }
            log = out / "analysis.log";
#ifdef _WIN32
            program = "py.exe";
            args = {"-3", (root / "tools" / "analyze.py").u8string(), out.u8string()};
#else
            program = "python3";
            args = {(root / "tools" / "analyze.py").u8string(), out.u8string()};
#endif
        }

#ifdef _WIN32
        if (kind == "analysis" && !proc.start(program, args, root, log, notice)) {
            program = "python.exe";
            args.erase(args.begin());
            notice.clear();
            if (!proc.start(program, args, root, log, notice)) {
                status = "Python 3.9+ required";
                task.clear();
                return;
            }
        }
#endif
        if (proc.active() || proc.start(program, args, root, log, notice)) {
            status = kind == "benchmark"  ? "Experiment running"
                     : kind == "analysis" ? "Analyzing CSV"
                                          : "Validating search";
            console.clear();
            SetTargetFPS(5);
        } else {
            status = "Launch failed";
            task.clear();
        }
    }
    void request_stop() {
        if (task != "benchmark" || !proc.active() || stop)
            return;
        std::ofstream f(out / "STOP_REQUESTED");
        f << "stop after active batch\n";
        f.close();
        if (!f) {
            notice = "Could not write stop request.";
            return;
        }
        stop = true;
        status = "Stopping after current batch";
    }
    void tick() {
        int code = 0;
        if (proc.poll(code)) {
            lastCode = code;
            refresh(true);
            status = code                  ? "Process failed (" + std::to_string(code) + ")"
                     : task == "benchmark" ? (done == total ? "Experiment complete"
                                              : stop        ? "Stopped - resume available"
                                                            : "Experiment incomplete")
                     : task == "analysis"  ? "Analysis complete"
                                           : "Self-test passed";
            task.clear();
            stop = false;
            SetTargetFPS(30);
        }
        if (proc.active() && GetTime() >= nextPoll) {
            refresh();
            nextPoll = GetTime() + 1.5;
        }
    }
    void open(const fs::path &p) {
        if (proc.active()) {
            notice = "Open files after the active process finishes.";
            return;
        }
        if (!fs::exists(p)) {
            notice = "File not available yet. Run the benchmark or analysis.";
            return;
        }
        open_local(p);
    }
};
static void stat(Rectangle r, const string &name, const string &value, const string &sub, Color c = ACCENT) {
    box(r, PANEL);
    label(name, r.x + 14, r.y + 12);
    text(value, r.x + 14, r.y + 32, 29, c);
    label(clip(sub, r.width - 28, 13), r.x + 14, r.y + 67);
}
static void pairrow(float x, float y, float w, const string &k, const string &v) {
    label(k, x, y + 2);
    text(clip(v, w * .59f, 15), x + w * .39f, y, 15);
    DrawLineEx({x, y + 24}, {x + w, y + 24}, 1, EDGE);
}
static void render(App &a, float W, float H) {
    float m = 22, content = W - 2 * m;
    bool idle = !a.proc.active();
    DrawRectangle(0, 0, (int)W, 76, PANEL);
    DrawRectangleRounded({m, 17, 40, 40}, .25f, 8, ACCENT);
    text("W*", m + 7, 27, 19, DARK);
    text("WAStar  /  Research Lab", m + 54, 16, 23);
    label("NPC PATHFINDING BENCHMARK  /  REVISION 2", m + 54, 46);
    text("RAYLIB", W - 90, 18, 14, BLUEC);
    label("v5.5  /  x64", W - 102, 40);
    float nav = 92;
    const char *tabs[] = {"Overview", "Protocol", "Results", "Route viewer"};
    for (int i = 0; i < 4; ++i) {
        Rectangle r{m + i * 112, nav, 104, 34};
        if (button(r, tabs[i], true, a.tab == i))
            a.tab = i;
    }
    string state = a.configOK ? "PROTOCOL LOCKED" : "CONFIG INVALID";
    text(state, W - m - tw(state, 14), nav + 9, 14, a.configOK ? ACCENT : REDC);
    float y = 144;
    if (a.tab == 0) {
        float gap = 12, sw = (content - 2 * gap) / 3;
        stat({m, y, sw, 96}, "BATCH PROGRESS", std::to_string(a.done) + " / " + std::to_string(a.total),
             a.caption());
        stat({m + sw + gap, y, sw, 96}, "ROUTE OBSERVATIONS",
             std::array<string, 4>{"250", "3,450", "2,100", "37,800"}[a.preset], "Planned, not measured",
             BLUEC);
        stat({m + 2 * (sw + gap), y, sw, 96}, "EXECUTION", "1 / 8", "Serial / parallel workers", AMBER);
        y += 108;
        float left = content * .58f - 6, right = content - left - 12;
        box({m, y, left, 190}, PANEL);
        box({m + left + 12, y, right, 190}, PANEL);
        float x = m + 16;
        text("Experiment controls", x, y + 12, 19);
        float bw = (left - 50) / 4;
        const char *options[] = {"Quick test", "Reviewer", "V1 smoke", "V1 full"};
        for (int i = 0; i < 4; ++i)
            if (button({x + i * (bw + 6), y + 42, bw, 32}, options[i], idle, a.preset == i)) {
                a.preset = i;
                a.editing = false;
                a.select();
            }
        label("RUN NAME", x, y + 83);
        Rectangle inp{x + 92, y + 78, left - 124, 31};
        box(inp, BG, a.editing ? ACCENT : EDGE);
        text(clip(a.runName, inp.width - 14, 15), inp.x + 8, inp.y + 7, 15);
        if (idle && clicked)
            a.editing = CheckCollisionPointRec(mouse, inp);
        if (a.editing && idle) {
            string old = a.runName;
            int c = GetCharPressed();
            while (c > 0) {
                if (c < 128 && a.runName.size() < 32 &&
                    ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                     c == '-'))
                    a.runName += char(c);
                c = GetCharPressed();
            }
            if (IsKeyPressed(KEY_BACKSPACE) && !a.runName.empty())
                a.runName.pop_back();
            if (IsKeyPressed(KEY_ENTER))
                a.editing = false;
            if (old != a.runName && valid_name(a.runName))
                a.select();
        }
        float third = (left - 56) / 3;
        bool go = idle && a.configOK && valid_name(a.runName);
        if (button({x, y + 120, third, 36}, "Self-test", go))
            a.start("self-test");
        if (button({x + third + 12, y + 120, third, 36}, a.done == 0 ? "Run" : "Resume",
                   go && (a.done < a.total || !fs::exists(a.out / "raw_batches.csv")), true))
            a.start("benchmark");
        if (button({x + 2 * (third + 12), y + 120, third, 36}, a.stop ? "Stopping..." : "Stop safely",
                   !idle && a.task == "benchmark" && !a.stop))
            a.request_stop();
        label(clip("results/" + a.out.filename().u8string(), left - 32, 13), x, y + 166);
        x = m + left + 28;
        text("Run status", x, y + 12, 19);
        text(clip(a.status, right - 32, 17), x, y + 46, 17, idle ? INK : ACCENT);
        Rectangle bar{x, y + 80, right - 32, 12};
        DrawRectangleRounded(bar, .6f, 8, BG);
        if (a.done > 0)
            DrawRectangleRounded(
                {bar.x, bar.y, bar.width * std::min(1.f, float(a.done) / a.total), bar.height}, .6f, 8,
                ACCENT);
        label(fixed(100.0 * a.done / a.total) + "% of batches committed", x, y + 101);
        label(a.review() ? "S / P / N / Q / QN    |    w = 1.2" : "FIFO  /  one active route", x, y + 127);
        label("Stop preserves completed batches.", x, y + 150);
        y += 202;
        box({m, y, content, std::max(60.f, H - y - 48)}, PANEL);
        text("Activity log", m + 14, y + 12, 18);
        label("Child process output", W - m - 153, y + 16);
        int maxRows = std::max(1, int((H - y - 90) / 19));
        int available = static_cast<int>(a.console.size());
        if (CheckCollisionPointRec(mouse, {m, y, content, H - y - 48})) {
            a.logOffset =
                std::clamp(a.logOffset + int(GetMouseWheelMove() * 3), 0, std::max(0, available - maxRows));
        }
        int end = std::max(0, available - a.logOffset), start = std::max(0, end - maxRows);
        if (available == 0)
            label("No activity yet. Start with Self-test.", m + 14, y + 45);
        for (int i = start; i < end; ++i) {
            auto &l = a.console[i];
            text(clip(l, content - 28, 14), m + 14, y + 43 + (i - start) * 19, 14,
                 l.find("ERROR") != string::npos ? REDC
                 : l.rfind("PROGRESS", 0) == 0   ? ACCENT
                                                 : MUTED);
        }
    } else if (a.tab == 1) {
        float w = (content - 12) / 2;
        box({m, y, w, 365}, PANEL);
        box({m + w + 12, y, w, 365}, PANEL);
        float x = m + 16;
        text(a.review() ? "Reviewer controls" : "Factorial design", x, y + 14, 21);
        std::vector<std::pair<string, string>> v = {{"Grid A", "1,200 x 2,000"},
                                                    {"Grid B", "5,000 x 5,000"},
                                                    {"Weights", "1 / 1.1 / 1.2 / 1.4 / 1.8 / 3.4"},
                                                    {"Mode", "Serial + parallel"},
                                                    {"NPC loads", "25 / 50 / 100"},
                                                    {"Seeds", "1945 / 2027 / 4099"},
                                                    {"Repeats", "3 per seed and condition"},
                                                    {"Conditions", "72 x 3 seeds x 3 repeats"}};
        if (a.review())
            v = {{"Workload", a.quick() ? "64 x 80 / test only" : "6 grids + 3 game maps"},
                 {"Weight", "1.2 / Manhattan"},
                 {"S / N", "Serial / permanently closed"},
                 {"P", "8 owners + coordinator"},
                 {"Q / QN", "8 independent requests"},
                 {"Round caps", "8 / 32 / 128"},
                 {"Warm-up", "None / fresh processes"},
                 {"BFS checks", a.quick() ? "100" : "525 including V1 sample"}};
        for (size_t i = 0; i < v.size(); ++i)
            pairrow(x, y + 54 + 36 * i, w - 32, v[i].first, v[i].second);
        x = m + w + 28;
        text("Controlled environment", x, y + 14, 21);
        v = {{"Obstacle", "35% static"},
             {"Movement", "4 directions / cost 1"},
             {"Heuristic", "Manhattan"},
             {"Near", "0 < D <= 15%"},
             {"Medium", "15% < D <= 45%"},
             {"Far", "D > 45%"},
             {"Scheduling", "FIFO / one active request"},
             {"Parallel", "8 owners / quantum 32"}};
        if (a.review())
            v = {{"Controls", a.quick() ? "5 test batches" : "30 synthetic + 45 game"},
                 {"Sensitivity", a.quick() ? "3 quick batches" : "27 game batches"},
                 {"Long queue", a.quick() ? "Excluded" : "6 batches of 100"},
                 {"Without counters", a.quick() ? "2 quick batches" : "12 S / P batches"},
                 {"Synthetic seeds", "1945 / 2027 / 4099"},
                 {"Additional seeds", "5003 / 6007 / 7001"},
                 {"Game layouts", "brc100d / den520d / ost003d"},
                 {"Measurements", "Latency / RSS / worker waits"}};
        for (size_t i = 0; i < v.size(); ++i)
            pairrow(x, y + 54 + 36 * i, w - 32, v[i].first, v[i].second);
        y += 377;
        box({m, y, content, 76}, PANEL);
        text("Read-only research preset", m + 14, y + 12, 18);
        label(clip(a.review() ? "Run GetMaps.bat once for Reviewer. Quick test runs offline."
                              : "100 valid pairs/map; 25 and 50 are prefixes. Extra seeds and quantum are "
                                "documented choices.",
                   content - 180, 13),
              m + 14, y + 38);
        if (button({W - m - 150, y + 15, 135, 34}, "Open config", idle))
            a.open(a.review() ? a.root / "src" / "plan.hpp" : a.root / "config" / "proposal.ini");
    } else if (a.tab == 2) {
        float w = (content - 12) * .58f;
        box({m, y, w, 350}, PANEL);
        box({m + w + 12, y, content - w - 12, 350}, PANEL);
        float x = m + 16;
        text("Export center", x, y + 14, 21);
        label("Open files in your default spreadsheet / text app", x, y + 42);
        std::vector<std::pair<string, fs::path>> files = {
            {"Raw requests", a.out / "raw_requests.csv"},
            {"Raw batches", a.out / "raw_batches.csv"},
            {"Article table - batch", a.out / "analysis" / "article_table_batch.csv"},
            {"Article table - distance", a.out / "analysis" / "article_table_distance.csv"},
            {"Paired speedup", a.out / "analysis" / "summary_paired_batches.csv"},
            {"Scalability", a.out / "analysis" / "summary_scalability.csv"}};
        if (a.review())
            files = {{"Raw requests", a.out / "raw_requests.csv"},
                     {"Raw batches", a.out / "raw_batches.csv"},
                     {"Mode summary", a.out / "analysis" / "modes.csv"},
                     {"Barrier and idle time", a.out / "analysis" / "workers.csv"},
                     {"Geometric speedups", a.out / "analysis" / "ratios.csv"},
                     {"Round-cap sensitivity", a.out / "analysis" / "sensitivity.csv"}};
        else {
            files[2] = {"Quality and time", a.out / "analysis" / "conditions.csv"};
            files[4] = {"Geometric speedups", a.out / "analysis" / "speedups.csv"};
        }
        for (size_t i = 0; i < files.size(); ++i) {
            auto r = files[i];
            bool exists = idle && valid_name(a.runName) && fs::exists(r.second) && (i < 2 || a.analysisFresh);
            label(r.first, x, y + 79 + 37 * i, INK);
            if (button({m + w - 117, y + 70 + 37 * i, 101, 29}, exists ? "Open CSV" : "Not ready", exists))
                a.open(r.second);
        }
        x = m + w + 28;
        float rw = content - w - 44;
        text("Data validation", x, y + 14, 21);
        label(a.caption(), x, y + 43, a.quick() ? AMBER : ACCENT);
        if (a.check.empty())
            label("Run analysis to generate current checks.", x, y + 77);
        else
            for (size_t i = 0; i < std::min<size_t>(a.check.size(), 9); ++i)
                text(clip(a.check[i], rw, 13), x, y + 76 + 23 * i, 13, i == 0 ? BLUEC : MUTED);
        y += 362;
        box({m, y, content, 76}, PANEL);
        if (button({m + 14, y + 16, 156, 40}, "Analyze CSV", idle && a.done > 0 && valid_name(a.runName),
                   true))
            a.start("analysis");
        if (button({m + 182, y + 16, 145, 40}, "Open results", idle && fs::exists(a.out)))
            a.open(a.out);
        if (button({m + 339, y + 16, 130, 40}, "Refresh", idle))
            a.refresh(true);
        if (button({m + 482, y + 16, 148, 40}, "View report",
                   idle && a.analysisFresh && fs::exists(a.out / "analysis" / "report.html")))
            a.open(a.out / "analysis" / "report.html");
        label("Analysis uses Python 3.9+", m + 645, y + 29);
    } else {
        auto &v = a.viewer;
        float pane = content * .68f;
        box({m, y, pane, H - y - 49}, PANEL);
        box({m + pane + 12, y, content - pane - 12, H - y - 49}, PANEL);
        text("Recorded route", m + 16, y + 14, 21);
        label("Offline preview / obstacle density", m + 16, y + 43);
        float x = m + pane + 28, rw = content - pane - 44;
        text("Select result", x, y + 14, 20);
        if (button({x, y + 48, rw, 35}, "Load completed batches", idle && a.done > 0 && valid_name(a.runName),
                   true))
            v.load_jobs(a.out);
        if (!idle) {
            label("Viewer disabled during benchmark.", m + 16, y + 88, AMBER);
        } else if (v.jobs.empty()) {
            label("Run a profile, then load saved routes.", m + 16, y + 88);
        } else {
            float bw = (rw - 8) / 2;
            if (button({x, y + 96, bw, 32}, "Prev batch", v.index > 0)) {
                --v.index;
                v.load_batch(a.out);
            }
            if (button({x + bw + 8, y + 96, bw, 32}, "Next batch", v.index + 1 < int(v.jobs.size()))) {
                ++v.index;
                v.load_batch(a.out);
            }
            auto j = v.jobs.at(v.index);
            label("Batch " + std::to_string(v.index + 1) + " / " + std::to_string(v.jobs.size()), x, y + 140);
            text(j[2] + " x " + j[3], x, y + 162, 20);
            label("Seed " + j[4] + " / repeat " + j[5], x, y + 192);
            label("Weight " + j[6] + " / " + j[7], x, y + 217);
            label(j[8] + " NPC requests" + (j.size() == 12 ? "  /  " + j[10] + "  /  " + j[11] : ""), x,
                  y + 242);
            if (button({x, y + 270, bw, 32}, "Prev NPC", v.npc > 0)) {
                --v.npc;
                v.load_route();
            }
            if (button({x + bw + 8, y + 270, bw, 32}, "Next NPC", v.npc + 1 < int(v.routes.size()))) {
                ++v.npc;
                v.load_route();
            }
            text(clip(v.detail, rw, 15), x, y + 319, 15, ACCENT);
            label("Green: saved route", x, y + 352, ACCENT);
            label("Orange: start / blue: goal", x, y + 375);
            label("Map cells are aggregated.", x, y + 398);
            float availW = pane - 32, availH = H - y - 132;
            float k = std::min(availW / v.w, availH / v.h);
            float dw = v.w * k, dh = v.h * k, ox = m + (pane - dw) / 2, oy = y + 70 + (availH - dh) / 2;
            float cw = dw / v.sx, ch = dh / v.sy;
            for (int yy = 0; yy < v.sy; ++yy)
                for (int xx = 0; xx < v.sx; ++xx) {
                    float d = v.cells[yy * v.sx + xx] / 255.f;
                    DrawRectangleRec({ox + xx * cw, oy + yy * ch, cw + .3f, ch + .3f},
                                     mix(Color{42, 63, 83, 255}, Color{8, 13, 22, 255}, d));
                }
            auto pos = [&](Vector2 p) { return Vector2{ox + p.x * dw, oy + p.y * dh}; };
            for (size_t i = 1; i < v.points.size(); ++i)
                DrawLineEx(pos(v.points[i - 1]), pos(v.points[i]), 2, ACCENT);
            if (!v.points.empty()) {
                DrawCircleV(pos(v.points.front()), 5, AMBER);
                DrawCircleV(pos(v.points.back()), 5, BLUEC);
            }
        }
    }
    DrawRectangle(0, (int)H - 35, (int)W, 35, BG);
    DrawLineEx({m, H - 35}, {W - m, H - 35}, 1, EDGE);
    string note = !a.notice.empty() ? a.notice
                  : !idle
                      ? "Benchmark is isolated; UI is throttled to 5 FPS. Minimize for final measurements."
                      : "x64  /  GetMaps.bat prepares game maps for Reviewer. Quick test uses no downloads.";
    text(clip(note, content, 13), m, H - 24, 13, a.notice.empty() ? MUTED : AMBER);
}
int main() {
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_HIGHDPI);
    InitWindow(1100, 700, "WAStar Research Lab");
    SetWindowMinSize(920, 650);
    SetExitKey(KEY_NULL);
    SetTargetFPS(30);
    font = GetFontDefault();
#ifdef _WIN32
    if (FileExists("C:/Windows/Fonts/segoeui.ttf")) {
        Font f = LoadFontEx("C:/Windows/Fonts/segoeui.ttf", 40, nullptr, 0);
        if (f.texture.id != GetFontDefault().texture.id && f.texture.id) {
            font = f;
            customFont = true;
            SetTextureFilter(font.texture, TEXTURE_FILTER_BILINEAR);
        }
    }
#endif
    try {
        App a;
        bool quit = false;
        while (!quit) {
            if (WindowShouldClose()) {
                if (a.proc.active()) {
                    a.notice = "Process active. Stop safely or wait for completion before closing.";
                    if (a.task == "benchmark")
                        a.request_stop();
                } else
                    quit = true;
            }
            a.tick();
            if (quit)
                break;
            float sw = float(GetScreenWidth()), sh = float(GetScreenHeight());
            scaleUI = std::clamp(std::min(sw / 1000.f, sh / 680.f), .9f, 1.45f);
            float W = sw / scaleUI, H = sh / scaleUI;
            mouse = GetMousePosition();
            mouse.x /= scaleUI;
            mouse.y /= scaleUI;
            clicked = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
            BeginDrawing();
            ClearBackground(BG);
            Camera2D cam{};
            cam.zoom = scaleUI;
            BeginMode2D(cam);
            try {
                render(a, W, H);
            } catch (const std::exception &e) {
                a.notice = e.what();
            }
            EndMode2D();
            EndDrawing();
        }
    } catch (const std::exception &e) {
        TraceLog(LOG_ERROR, "%s", e.what());
        if (customFont)
            UnloadFont(font);
        CloseWindow();
        return 1;
    }
    if (customFont)
        UnloadFont(font);
    CloseWindow();
    return 0;
}
