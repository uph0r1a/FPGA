// End-to-end test: the REAL camera/bin/sender (C++) drives the virtual board over a serial port, in real time.
//
//     virtual_board/bin/test_e2e              one run of each scenario (about 2 minutes)
//     virtual_board/bin/test_e2e --runs 3     the "works three times in a row" acceptance check
//     virtual_board/bin/test_e2e --only keyboard | video | modes
//     virtual_board/bin/test_e2e --web-port 8282 --tcp-port 7979     other ports (default 8181 and 7878)
//
// Scenarios
//   keyboard  sender --fake, with scripted key presses (levels 0 0, 3 1, 0 3, 2 2, 1 0), then the sender stops
//   video     sender --video on a generated video with known traffic, thresholds chosen by tune_thresholds
//   modes     sender --fake with the commands ped / night on|off / em ns|ew|off: a pedestrian press gives one 6 s walk phase,
//             night mode starts at an all-red and flashes, an emergency vehicle gets and keeps its green, and when the
//             sender is stopped during an emergency the board drops it by itself (watchdog)
//
// What is checked (all taken from what the simulated FPGA itself reports, in simulated time):
//   1. Bytes: the board received exactly the bytes the sender intended (keyboard), at about two per second.
//   2. Lamps: every green lasts exactly 4 s + 2 s x level, for the level that was in force when it started
//      (levels come from the bytes the board RECEIVED; greens too close to a level change are skipped).
//   3. Watchdog: after the sender stops, a later green is the fallback length (6 s).
//   4. Safety, on every lamp change: never two non-red roads, exactly one lamp lit per road.
//   5. Video only: the levels reach the board at the right moments (empty, NS busy, EW busy, both, one car, empty).
//   6. The simulation kept up with real time (no lag warning).
//   7. Modes scenario: safety on every lamp change (a green never shares the junction, nothing changes during a walk phase, dark
//      lamps only in night mode), and the exact behaviour of each mode, from the state the simulated FPGA reports.
//
// The build (./build_cpp.sh) puts the programs in camera/bin/ and virtual_board/bin/. Build the camera programs first.
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "json_lite.hpp"

namespace fs = std::filesystem;
using jl::Json;

static int WEB_PORT = 8181, TCP_PORT = 7878; // change with --web-port / --tcp-port (e.g. to run two copies side by side)
static const int MARGIN_MS = 25;             // greens starting this close to a level change are skipped (either answer is right there)

struct KeyPress
{
    double at;
    const char *line;
};
static const KeyPress FAKE_SCRIPT[] = {{0.3, "0 0"}, {2.0, "3 1"}, {7.0, "0 3"}, {12.0, "2 2"}, {17.0, "1 0"}};
static const double FAKE_STOP_AT = 21.0;
static const int FAKE_BYTES[] = {0x00, 0x0D, 0x03, 0x0A, 0x04}; // pack(ns, ew) of the script above, in order

static fs::path g_root; // the project folder
static fs::path camera_program(const char *name) { return g_root / "camera" / "bin" / name; }

static double seconds_now()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
static void sleep_seconds(double s)
{
    if (s > 0)
        std::this_thread::sleep_for(std::chrono::duration<double>(s));
}
static std::string last_chars(const std::string &text, std::size_t count)
{
    std::string t = text;
    while (!t.empty() && (t.back() == '\n' || t.back() == ' '))
        t.pop_back();
    return t.size() > count ? t.substr(t.size() - count) : t;
}

// ------------------------------------------------------------------------------------------ running programs
struct Child
{
    pid_t pid = -1;
    int stdin_fd = -1;  // we write to the program here (-1 if not used)
    int stderr_fd = -1; // we read its error output here
    int exit_code = -1;

    // Waits up to `timeout` seconds. Returns true if it ended (exit_code is set).
    bool wait(double timeout)
    {
        double until = seconds_now() + timeout;
        for (;;)
        {
            int status = 0;
            pid_t r = waitpid(pid, &status, WNOHANG);
            if (r == pid)
            {
                exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
                return true;
            }
            if (seconds_now() >= until)
                return false;
            usleep(20000);
        }
    }
    void kill_now()
    {
        if (pid > 0)
        {
            kill(pid, SIGKILL);
            int status;
            waitpid(pid, &status, 0);
            pid = -1;
        }
    }
    std::string read_stderr()
    { // everything the program wrote to its error output (call after it ended)
        std::string all;
        char buffer[1024];
        int flags = fcntl(stderr_fd, F_GETFL);
        fcntl(stderr_fd, F_SETFL, flags | O_NONBLOCK);
        ssize_t n;
        while ((n = read(stderr_fd, buffer, sizeof buffer)) > 0)
            all.append(buffer, static_cast<std::size_t>(n));
        return all;
    }
    void write_line(const std::string &line)
    {
        std::string text = line + "\n";
        if (::write(stdin_fd, text.data(), text.size()) < 0)
        {
        }
    }
};

static Child spawn(const std::vector<std::string> &args, bool want_stdin)
{
    int in_pipe[2] = {-1, -1}, err_pipe[2];
    if (want_stdin && pipe(in_pipe) != 0)
    {
        std::perror("pipe");
        std::exit(1);
    }
    if (pipe(err_pipe) != 0)
    {
        std::perror("pipe");
        std::exit(1);
    }
    pid_t pid = fork();
    if (pid == 0)
    {
        if (want_stdin)
            dup2(in_pipe[0], 0);
        int devnull = open("/dev/null", O_WRONLY);
        dup2(devnull, 1);
        dup2(err_pipe[1], 2);
        if (want_stdin)
        {
            close(in_pipe[0]);
            close(in_pipe[1]);
        }
        close(err_pipe[0]);
        close(err_pipe[1]);
        close(devnull);
        std::vector<char *> argv;
        for (const std::string &a : args)
            argv.push_back(const_cast<char *>(a.c_str()));
        argv.push_back(nullptr);
        execv(argv[0], argv.data());
        std::fprintf(stderr, "could not start %s: %s\n", argv[0], std::strerror(errno));
        _exit(127);
    }
    Child child;
    child.pid = pid;
    if (want_stdin)
    {
        close(in_pipe[0]);
        child.stdin_fd = in_pipe[1];
    }
    close(err_pipe[1]);
    child.stderr_fd = err_pipe[0];
    return child;
}

// Runs a program to the end and returns what it printed on standard output.
static std::string run_and_capture(const std::vector<std::string> &args)
{
    int out_pipe[2];
    if (pipe(out_pipe) != 0)
    {
        std::perror("pipe");
        std::exit(1);
    }
    pid_t pid = fork();
    if (pid == 0)
    {
        dup2(out_pipe[1], 1);
        close(out_pipe[0]);
        close(out_pipe[1]);
        std::vector<char *> argv;
        for (const std::string &a : args)
            argv.push_back(const_cast<char *>(a.c_str()));
        argv.push_back(nullptr);
        execv(argv[0], argv.data());
        _exit(127);
    }
    close(out_pipe[1]);
    std::string output;
    char buffer[4096];
    ssize_t n;
    while ((n = read(out_pipe[0], buffer, sizeof buffer)) > 0)
        output.append(buffer, static_cast<std::size_t>(n));
    close(out_pipe[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    {
        std::fprintf(stderr, "%s failed\n", args[0].c_str());
        std::exit(1);
    }
    return output;
}

// ------------------------------------------------------------------------------------------ the virtual board
struct Event
{
    char kind;
    long long ms;
    int pins = 0, byte = 0;
    int state = 0, modes = 0, walk = 0, pending = 0, lost = 0; // 'S' events
};

// A tiny web client: GET http://127.0.0.1:WEB_PORT/<path>, returns the body (throws if it cannot connect).
static std::string http_get(const std::string &path)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    timeval timeout{5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(WEB_PORT);
    if (connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof address) != 0)
    {
        close(fd);
        throw std::runtime_error("cannot connect");
    }
    std::string request = "GET " + path + " HTTP/1.0\r\nHost: localhost\r\n\r\n";
    if (send(fd, request.data(), request.size(), MSG_NOSIGNAL) < 0)
    {
        close(fd);
        throw std::runtime_error("cannot send");
    }
    std::string response;
    char buffer[4096];
    ssize_t n;
    while ((n = recv(fd, buffer, sizeof buffer, 0)) > 0)
        response.append(buffer, static_cast<std::size_t>(n));
    close(fd);
    std::size_t body = response.find("\r\n\r\n");
    if (body == std::string::npos)
        throw std::runtime_error("bad answer");
    return response.substr(body + 4);
}

struct VirtualBoard
{
    Child process;

    VirtualBoard()
    {
        process = spawn({(g_root / "virtual_board" / "bin" / "virtual_board").string(), "--web-port", std::to_string(WEB_PORT), "--tcp-port",
                         std::to_string(TCP_PORT), "--no-pty"},
                        false);
        for (int i = 0; i < 240; i++)
        { // up to 2 minutes: the first run compiles the design
            try
            {
                if (get("/state").has("hz"))
                    return; // (while the chip is still being compiled the answer is {"building":true})
                sleep_seconds(0.5);
            }
            catch (const std::exception &)
            {
                if (process.wait(0))
                {
                    std::fprintf(stderr, "virtual board did not start:\n%s\n", process.read_stderr().c_str());
                    std::exit(1);
                }
                sleep_seconds(0.5);
            }
        }
        std::fprintf(stderr, "virtual board did not start in time\n");
        std::exit(1);
    }
    ~VirtualBoard()
    { // stop it politely (it then stops its simulation and frees its ports), by force only if that takes too long
        if (process.pid > 0)
            kill(process.pid, SIGINT);
        if (!process.wait(5))
            process.kill_now();
    }

    Json get(const std::string &path) { return Json::parse(http_get(path)); }

    std::vector<Event> events()
    {
        std::vector<Event> out;
        long long next = 0;
        for (;;)
        {
            Json r = get("/events?since=" + std::to_string(next));
            for (const Json &e : r["events"].items)
            {
                Event ev;
                ev.kind = e["k"].text[0];
                ev.ms = e["ms"].as_int();
                if (ev.kind == 'P')
                    ev.pins = static_cast<int>(e["pins"].as_int());
                if (ev.kind == 'R')
                    ev.byte = static_cast<int>(e["byte"].as_int());
                if (ev.kind == 'S')
                {
                    ev.state = static_cast<int>(e["state"].as_int());
                    ev.modes = static_cast<int>(e["modes"].as_int());
                    ev.walk = static_cast<int>(e["walk"].as_int());
                    ev.pending = static_cast<int>(e["pending"].as_int());
                    ev.lost = static_cast<int>(e["lost"].as_int());
                }
                out.push_back(ev);
            }
            long long new_next = r["next"].as_int();
            if (new_next == next || r["events"].items.empty())
                return out;
            next = new_next;
        }
    }
};

static Child spawn_sender(std::vector<std::string> args, bool want_stdin)
{
    args.insert(args.begin(), camera_program("sender").string());
    args.push_back("--port");
    args.push_back("socket://localhost:" + std::to_string(TCP_PORT));
    return spawn(args, want_stdin);
}

// ------------------------------------------------------------------------------------------ analysis of the board's event stream
static int lamp_of(int pins, bool ns)
{
    int lit = pins & 0x3F;                // lamp outputs, 1 = lit
    return ns ? (lit >> 3) & 7 : lit & 7; // bit2 = red, bit1 = yellow, bit0 = green
}
static int popcount3(int v) { return (v & 1) + ((v >> 1) & 1) + ((v >> 2) & 1); }

struct Green
{
    bool ns;
    long long start_ms, end_ms;
};
struct Received
{
    long long ms;
    int byte;
};
struct Analysis
{
    std::vector<Green> greens;
    std::vector<Received> rx;
    std::vector<std::string> errors;
};

static Analysis analyse(const std::vector<Event> &events)
{
    Analysis a;
    long long start[2] = {-1, -1}; // [0] = NS, [1] = EW
    char text[160];
    for (const Event &e : events)
    {
        if (e.kind == 'R')
        {
            a.rx.push_back({e.ms, e.byte});
        }
        else if (e.kind == 'P')
        {
            int ns = lamp_of(e.pins, true), ew = lamp_of(e.pins, false);
            if (popcount3(ns) != 1 || popcount3(ew) != 1)
            {
                std::snprintf(text, sizeof text, "t=%lld ms: a road does not show exactly one lamp (pins %02x)", e.ms, e.pins);
                a.errors.push_back(text);
            }
            if (!((ns & 4) || (ew & 4)))
            {
                std::snprintf(text, sizeof text, "t=%lld ms: neither road is red (pins %02x)", e.ms, e.pins);
                a.errors.push_back(text);
            }
            int roads[2] = {ns, ew};
            for (int r = 0; r < 2; r++)
            {
                if ((roads[r] & 1) && start[r] < 0)
                    start[r] = e.ms;
                if (!(roads[r] & 1) && start[r] >= 0)
                {
                    a.greens.push_back({r == 0, start[r], e.ms});
                    start[r] = -1;
                }
            }
        }
    }
    return a;
}

// Level the board should be using at time t, from the bytes it received (watchdog: 3 s of silence -> level 1).
static int level_at(const std::vector<Received> &rx, long long t_ms, bool ns)
{
    const Received *last = nullptr;
    for (const Received &r : rx)
        if (r.ms <= t_ms)
            last = &r;
    if (!last || t_ms - last->ms >= 3000 || (last->byte >> 4))
        return 1;
    return ns ? (last->byte >> 2) & 3 : last->byte & 3;
}

struct GreenCheck
{
    std::vector<std::string> problems;
    int checked = 0, skipped = 0, fallback = 0;
};

static GreenCheck check_greens(const std::vector<Green> &greens, const std::vector<Received> &rx, long long stop_ms)
{
    GreenCheck c;
    char text[200];
    for (const Green &g : greens)
    {
        int before = level_at(rx, g.start_ms - MARGIN_MS, g.ns), after = level_at(rx, g.start_ms + MARGIN_MS, g.ns);
        if (before != after)
        {
            c.skipped++;
            continue;
        }
        c.checked++;
        long long want = (4 + 2 * before) * 1000;
        long long length = g.end_ms - g.start_ms;
        if (std::llabs(length - want) > 2)
        {
            std::snprintf(text, sizeof text, "%s green at %.2f s lasted %.3f s, expected %.0f s (level %d)", g.ns ? "NS" : "EW",
                          g.start_ms / 1000.0, length / 1000.0, want / 1000.0, before);
            c.problems.push_back(text);
        }
        else if (stop_ms >= 0 && g.start_ms > stop_ms + 3000 + MARGIN_MS && before == 1)
        {
            c.fallback++;
        }
    }
    return c;
}

// After the sender stopped, wait until a green that started after the 3 s timeout has finished.
static void wait_for_fallback_green(VirtualBoard &board, double timeout = 60)
{
    double until = seconds_now() + timeout;
    while (seconds_now() < until)
    {
        Analysis a = analyse(board.events());
        if (!a.rx.empty())
        {
            long long last_rx = a.rx.back().ms;
            for (const Green &g : a.greens)
                if (g.start_ms > last_rx + 3000 + MARGIN_MS)
                    return;
        }
        sleep_seconds(1);
    }
}

using Problems = std::vector<std::string>;
struct Outcome
{
    Problems problems;
    std::string summary;
};

// ------------------------------------------------------------------------------------------ scenarios
static Outcome run_keyboard()
{
    Outcome out;
    VirtualBoard board;
    double t0 = seconds_now();
    Child sender = spawn_sender({"--fake"}, true);
    for (const KeyPress &k : FAKE_SCRIPT)
    {
        sleep_seconds(t0 + k.at - seconds_now());
        sender.write_line(k.line);
    }
    sleep_seconds(t0 + FAKE_STOP_AT - seconds_now());
    kill(sender.pid, SIGINT);
    sender.wait(10);
    if (sender.exit_code != 0)
        out.problems.push_back("sender failed (exit " + std::to_string(sender.exit_code) + "): " + last_chars(sender.read_stderr(), 300));
    wait_for_fallback_green(board);
    std::vector<Event> events = board.events();
    Json state = board.get("/state");
    Analysis a = analyse(events);
    long long last_rx = a.rx.empty() ? 0 : a.rx.back().ms;

    // 1. bytes
    std::vector<int> seen;
    for (const Received &r : a.rx)
        if (seen.empty() || seen.back() != r.byte)
            seen.push_back(r.byte);
    std::vector<int> expected(std::begin(FAKE_BYTES), std::end(FAKE_BYTES));
    auto hex_list = [](const std::vector<int> &v)
    {
        std::string s = "[";
        for (std::size_t i = 0; i < v.size(); i++)
        {
            char b[16];
            std::snprintf(b, sizeof b, "%s0x%x", i ? ", " : "", v[i]);
            s += b;
        }
        return s + "]";
    };
    if (seen != expected)
        out.problems.push_back("board received byte sequence " + hex_list(seen) + ", expected " + hex_list(expected));
    double span = a.rx.size() > 1 ? (a.rx.back().ms - a.rx.front().ms) / 1000.0 : 0;
    double rate = span > 0 ? (static_cast<double>(a.rx.size()) - 1) / span : 0;
    char text[200];
    if (!(rate >= 1.7 && rate <= 2.3))
    {
        std::snprintf(text, sizeof text, "byte rate %.2f/s, expected about 2/s", rate);
        out.problems.push_back(text);
    }
    // 2, 3
    GreenCheck g = check_greens(a.greens, a.rx, last_rx);
    out.problems.insert(out.problems.end(), g.problems.begin(), g.problems.end());
    if (g.checked < 4)
        out.problems.push_back("only " + std::to_string(g.checked) + " greens could be checked");
    if (g.fallback < 1)
        out.problems.push_back("no fallback green seen after the sender stopped");
    // 4, 6
    for (std::size_t i = 0; i < a.errors.size() && i < 3; i++)
        out.problems.push_back(a.errors[i]);
    if (state["lag_ever"].as_bool())
        out.problems.push_back("simulation fell behind real time");
    std::snprintf(text, sizeof text, "%zu bytes at %.1f/s, %d greens checked (%d skipped), %d fallback green(s) after stop", a.rx.size(), rate, g.checked,
                  g.skipped, g.fallback);
    out.summary = text;
    return out;
}

// ---- the modes scenario
struct Span
{
    long long start, end; // simulated ms; end = -1 while still open
};

static const KeyPress MODES_SCRIPT[] = {{0.3, "0 0"}, {2.0, "ped"}, {18.0, "night on"}, {34.0, "night off"}, {40.0, "em ns"}, {52.0, "em off"}, {58.0, "em ew"}};
static const double MODES_STOP_AT = 66.0; // the sender is stopped while the EW emergency is still on

// Safety on every pin change, and the lists of walk phases, night periods and greens, from the event stream.
struct ModesAnalysis
{
    std::vector<Span> walks, nights;
    std::vector<Green> greens;                            // from the pins
    std::vector<std::pair<int, long long>> state_changes; // (state, ms)
    std::vector<Received> rx;
    std::vector<std::string> errors;
    int dark_pauses = 0;
};

static ModesAnalysis analyse_modes(const std::vector<Event> &events)
{
    ModesAnalysis a;
    char text[200];
    int pins = 0x00, state = 0, walk = 0;   // 0x00 = every lamp off
    long long walk_start = -1, night_start = -1, green_start[2] = {-1, -1};
    bool dark = false;
    std::set<long long> night_start_times; // the pin change that starts the flashing is printed just before the state change that explains it
    for (const Event &e : events)
        if (e.kind == 'S' && e.state == 8)
            night_start_times.insert(e.ms);
    auto err = [&](const std::string &what, long long ms)
    {
        if (a.errors.size() < 6)
        {
            std::snprintf(text, sizeof text, "t=%lld ms: %s", ms, what.c_str());
            a.errors.push_back(text);
        }
    };
    for (const Event &e : events)
    {
        if (e.kind == 'R')
            a.rx.push_back({e.ms, e.byte});
        if (e.kind == 'P')
        {
            if (walk && walk_start >= 0 && e.ms > walk_start)
                err("a lamp changed during a walk phase", e.ms);
            pins = e.pins;
            int lit_ns = lamp_of(pins, true), lit_ew = lamp_of(pins, false); // bit2 red, bit1 yellow, bit0 green
            int roads[2] = {lit_ns, lit_ew};
            if (popcount3(lit_ns) > 1 || popcount3(lit_ew) > 1)
                err("a road shows more than one lamp", e.ms);
            if ((lit_ns & 1) && lit_ew != 4)
                err("NS green while EW is not plain red", e.ms);
            if ((lit_ew & 1) && lit_ns != 4)
                err("EW green while NS is not plain red", e.ms);
            if ((lit_ns & 2) && !(lit_ew & 4))
                err("NS yellow while EW is not red", e.ms);
            if ((lit_ew & 2) && !(lit_ns & 4))
                err("EW yellow while NS is not red", e.ms);
            bool now_dark = lit_ns == 0 && lit_ew == 0;
            if ((lit_ns == 0) != (lit_ew == 0))
            { // one road dark and the other not: only possible in night mode, and then both are dark or show the flash pair
                if (!(state == 8 || night_start_times.count(e.ms) || night_start >= 0))
                    err("one road dark, the other lit, outside night mode", e.ms);
            }
            if (now_dark && !dark)
            {
                a.dark_pauses++;
                if (night_start < 0 && state != 8 && !night_start_times.count(e.ms))
                    err("all lamps dark outside night mode", e.ms);
            }
            dark = now_dark;
            for (int r = 0; r < 2; r++)
            {
                if ((roads[r] & 1) && green_start[r] < 0)
                    green_start[r] = e.ms;
                if (!(roads[r] & 1) && green_start[r] >= 0)
                {
                    a.greens.push_back({r == 0, green_start[r], e.ms});
                    green_start[r] = -1;
                }
            }
        }
        if (e.kind == 'S')
        {
            if (e.state != state)
            {
                a.state_changes.push_back({e.state, e.ms});
                if (e.state == 8)
                {
                    night_start = e.ms;
                    a.nights.push_back({e.ms, -1});
                }
                if (state == 8 && !a.nights.empty())
                {
                    a.nights.back().end = e.ms;
                    night_start = -1;
                }
                if (e.state == 8 && state != 0 && state != 3)
                    err("night mode started from a state that is not all-red", e.ms);
                if ((e.state == 1 || e.state == 4) && state != 0 && state != 3 && state != 1 && state != 4)
                    err("a green started from a state that is not all-red", e.ms);
            }
            if (e.walk && !walk)
            {
                walk_start = e.ms;
                a.walks.push_back({e.ms, -1});
            }
            if (!e.walk && walk && !a.walks.empty())
            {
                a.walks.back().end = e.ms;
                walk_start = -1;
            }
            walk = e.walk;
            state = e.state;
        }
    }
    return a;
}

// First received byte after `from_ms` for which pred(byte) holds; -1 if none.
template <typename Pred>
static long long first_rx(const std::vector<Received> &rx, long long from_ms, Pred pred)
{
    for (const Received &r : rx)
        if (r.ms >= from_ms && pred(r.byte))
            return r.ms;
    return -1;
}

static Outcome run_modes()
{
    Outcome out;
    VirtualBoard board;
    double t0 = seconds_now();
    Child sender = spawn_sender({"--fake"}, true);
    for (const KeyPress &k : MODES_SCRIPT)
    {
        sleep_seconds(t0 + k.at - seconds_now());
        sender.write_line(k.line);
    }
    sleep_seconds(t0 + MODES_STOP_AT - seconds_now());
    kill(sender.pid, SIGINT);
    sender.wait(10);
    if (sender.exit_code != 0)
        out.problems.push_back("sender failed (exit " + std::to_string(sender.exit_code) + "): " + last_chars(sender.read_stderr(), 300));
    wait_for_fallback_green(board);
    Json state = board.get("/state");
    ModesAnalysis a = analyse_modes(board.events());
    for (const std::string &e : a.errors)
        out.problems.push_back(e);
    char text[240];
    auto problem = [&](const char *fmt, double x = 0, double y = 0)
    { std::snprintf(text, sizeof text, fmt, x, y); out.problems.push_back(text); };
    auto has = [](int bit)
    { return [bit](int b)
      { return (b & bit) != 0; }; };
    auto lacks = [](int bit)
    { return [bit](int b)
      { return (b & bit) == 0; }; };

    // pedestrian: one press = exactly one walk phase of exactly 6 s, starting within one round of the press
    long long ped_rx = first_rx(a.rx, 0, has(0x10));
    if (ped_rx < 0)
        problem("the board never received the pedestrian byte");
    int walks_after = 0;
    for (const Span &w : a.walks)
    {
        walks_after++;
        if (w.end < 0)
            problem("a walk phase never ended");
        else if (std::llabs((w.end - w.start) - 6000) > 2)
            problem("a walk phase lasted %.3f s, expected 6 s", (w.end - w.start) / 1000.0);
        if (ped_rx >= 0 && (w.start < ped_rx || w.start > ped_rx + 16000))
            problem("the walk phase started at %.2f s, but the press arrived at %.2f s (expected within 16 s after it)", w.start / 1000.0, ped_rx / 1000.0);
    }
    if (walks_after != 1)
        problem("%.0f walk phases for one press (expected exactly 1)", walks_after);

    // night: starts from an all-red (checked in analyse_modes), flashes, ends within 1 s of the byte that switched it off
    long long night_on_rx = first_rx(a.rx, 0, has(0x20));
    long long night_off_rx = night_on_rx < 0 ? -1 : first_rx(a.rx, night_on_rx, lacks(0x20));
    if (night_on_rx < 0)
        problem("the board never received the night byte");
    if (a.nights.size() != 1)
        problem("%.0f night periods (expected 1)", static_cast<double>(a.nights.size()));
    else if (night_on_rx >= 0 && night_off_rx >= 0)
    {
        const Span &n = a.nights[0];
        if (n.start < night_on_rx || n.start > night_on_rx + 15000)
            problem("night mode started at %.2f s, requested at %.2f s (expected within 15 s, at an all-red)", n.start / 1000.0, night_on_rx / 1000.0);
        if (n.end < 0 || n.end < night_off_rx - 5 || n.end > night_off_rx + 1000)
            problem("night mode ended at %.2f s, switched off at %.2f s", n.end / 1000.0, night_off_rx / 1000.0);
        if (a.dark_pauses < 6)
            problem("only %.0f flashing pauses seen in night mode (expected at least 6)", a.dark_pauses);
    }

    // emergency vehicles: the green comes within 4 s and is held while the byte keeps saying so
    auto emergency_check = [&](bool ew, long long from, const char *name)
    {
        long long on = first_rx(a.rx, from, [ew](int b)
                                { return (b & 0x80) && (((b & 0x40) != 0) == ew); });
        if (on < 0)
        {
            problem("the board never received the emergency byte (%.0f)", ew);
            return;
        }
        long long off = first_rx(a.rx, on, [ew](int b)
                                 { return !((b & 0x80) && (((b & 0x40) != 0) == ew)); });
        int want_state = ew ? 4 : 1;
        long long start = -1, end = -1; // the green the emergency vehicle gets (or that was already lit when the byte arrived)
        for (std::size_t i = 0; i < a.state_changes.size(); i++)
        {
            long long next_change = i + 1 < a.state_changes.size() ? a.state_changes[i + 1].second : -1;
            if (a.state_changes[i].first == want_state && (a.state_changes[i].second >= on || next_change < 0 || next_change > on))
            {
                start = std::max(a.state_changes[i].second, on);
                end = next_change;
                break;
            }
        }
        std::string label = name;
        if (start < 0)
        {
            out.problems.push_back(label + ": no green for the emergency vehicle");
            return;
        }
        if (start - on > 4000)
        {
            std::snprintf(text, sizeof text, "%s: green came %.2f s after the byte (expected within 4 s)", name, (start - on) / 1000.0);
            out.problems.push_back(text);
        }
        if (end < 0)
        {
            out.problems.push_back(label + ": the green never ended");
            return;
        }
        if (off >= 0)
        {
            if (end < off - 5)
            {
                std::snprintf(text, sizeof text, "%s: the green ended at %.2f s, before the emergency byte stopped (%.2f s)", name, end / 1000.0, off / 1000.0);
                out.problems.push_back(text);
            }
            if (off - start >= 8000 && end - start < 8000)
            {
                std::snprintf(text, sizeof text, "%s: the green lasted only %.2f s (a normal green is 4 s; an emergency green is held)", name, (end - start) / 1000.0);
                out.problems.push_back(text);
            }
        }
        else
        {
            // the sender was stopped during this emergency: the watchdog (3 s) must drop it; the green then ends at its next timer end (4 s at level 0)
            long long last_rx = a.rx.back().ms;
            if (end > last_rx + 3000 + 4000 + 600)
            {
                std::snprintf(text, sizeof text, "%s: still green %.2f s after the last byte (the watchdog should have dropped the emergency)", name, (end - last_rx) / 1000.0);
                out.problems.push_back(text);
            }
        }
    };
    emergency_check(false, 0, "emergency NS");
    emergency_check(true, 0, "emergency EW (sender stopped meanwhile)");

    if (state["lag_ever"].as_bool())
        problem("simulation fell behind real time");
    std::snprintf(text, sizeof text, "%zu walk phase(s) of 6 s, night mode with %d flashing pauses, NS and EW emergencies held, fail-safe after the sender stopped", a.walks.size(), a.dark_pauses);
    out.summary = text;
    return out;
}

struct VideoWindow
{
    double from, to;
    int ns_level, ew_level;
};
// scenes of make_synthetic_video, away from the changes: (video seconds from, to, expected NS level, expected EW level)
static const VideoWindow VIDEO_WINDOWS[] = {{2.5, 3.5, 0, 0}, {5.5, 7.5, 3, 0}, {9.5, 11.5, 0, 3}, {13.5, 15.5, 2, 2}, {17.5, 19.5, 1, 0}, {21.5, 23.5, 0, 0}};

static Outcome run_video(const fs::path &tmp)
{
    Outcome out;
    std::string video = (tmp / "synthetic.avi").string();
    run_and_capture({camera_program("make_synthetic_video").string(), video});
    std::string tuned = run_and_capture({camera_program("tune_thresholds").string(), video, "--truth", (tmp / "synthetic.truth.csv").string()});
    std::vector<std::string> thresholds;
    std::istringstream lines(tuned);
    for (std::string line; std::getline(lines, line);)
    {
        const std::string key = "Thresholds for levels 1, 2, 3:";
        if (line.compare(0, key.size(), key) == 0)
        {
            std::istringstream numbers(line.substr(key.size()));
            double t;
            while (numbers >> t)
            {
                char b[32];
                std::snprintf(b, sizeof b, "%.5f", t);
                thresholds.push_back(b);
            }
        }
    }
    if (thresholds.size() != 3)
    {
        std::fprintf(stderr, "could not read the thresholds from tune_thresholds\n");
        std::exit(1);
    }

    VirtualBoard board;
    Child sender = spawn_sender({"--video", video, "--no-window", "--thresholds", thresholds[0], thresholds[1], thresholds[2]}, false);
    sender.wait(90);
    if (sender.exit_code != 0)
        out.problems.push_back("sender failed (exit " + std::to_string(sender.exit_code) + "): " + last_chars(sender.read_stderr(), 300));
    wait_for_fallback_green(board);
    std::vector<Event> events = board.events();
    Json state = board.get("/state");
    Analysis a = analyse(events);
    if (a.rx.empty())
    {
        out.problems.push_back("the board received no bytes");
        return out;
    }

    // 5. levels over video time (first byte = video time 0)
    long long t_first = a.rx.front().ms;
    char text[200];
    for (const VideoWindow &w : VIDEO_WINDOWS)
    {
        std::set<std::pair<int, int>> got;
        for (const Received &r : a.rx)
        {
            double t = static_cast<double>(r.ms - t_first) / 1000.0;
            if (w.from <= t && t < w.to)
                got.insert({(r.byte >> 2) & 3, r.byte & 3});
        }
        std::set<std::pair<int, int>> want{{w.ns_level, w.ew_level}};
        if (got != want)
        {
            std::string list;
            for (auto &p : got)
                list += (list.empty() ? "" : ", ") + std::string("(") + std::to_string(p.first) + ", " + std::to_string(p.second) + ")";
            std::snprintf(text, sizeof text, "video %.1f-%.1f s: board received levels [%s], expected [(%d, %d)]", w.from, w.to, list.c_str(), w.ns_level, w.ew_level);
            out.problems.push_back(text);
        }
    }
    // 2, 3
    GreenCheck g = check_greens(a.greens, a.rx, a.rx.back().ms);
    out.problems.insert(out.problems.end(), g.problems.begin(), g.problems.end());
    if (g.checked < 4)
        out.problems.push_back("only " + std::to_string(g.checked) + " greens could be checked");
    if (g.fallback < 1)
        out.problems.push_back("no fallback green seen after the video ended");
    for (std::size_t i = 0; i < a.errors.size() && i < 3; i++)
        out.problems.push_back(a.errors[i]);
    if (state["lag_ever"].as_bool())
        out.problems.push_back("simulation fell behind real time");
    std::snprintf(text, sizeof text, "%zu bytes, levels right in all %zu scenes, %d greens checked (%d skipped), %d fallback green(s) after the video ended", a.rx.size(),
                  sizeof VIDEO_WINDOWS / sizeof VIDEO_WINDOWS[0], g.checked, g.skipped, g.fallback);
    out.summary = text;
    return out;
}

// ------------------------------------------------------------------------------------------ main
int main(int argc, char **argv)
{
    int runs = 1;
    std::string only;
    for (int i = 1; i < argc; i++)
    {
        std::string a = argv[i];
        if (a == "--runs" && i + 1 < argc)
            runs = std::atoi(argv[++i]);
        else if (a == "--only" && i + 1 < argc)
            only = argv[++i];
        else if (a == "--web-port" && i + 1 < argc)
            WEB_PORT = std::atoi(argv[++i]);
        else if (a == "--tcp-port" && i + 1 < argc)
            TCP_PORT = std::atoi(argv[++i]);
        else
        {
            std::fprintf(stderr, "Usage: test_e2e [--runs N] [--only keyboard|video|modes] [--web-port N] [--tcp-port N]\n");
            return 2;
        }
    }
    if (!only.empty() && only != "keyboard" && only != "video" && only != "modes")
    {
        std::fprintf(stderr, "--only keyboard, video or modes\n");
        return 2;
    }

    std::error_code ec;
    fs::path self = fs::read_symlink("/proc/self/exe", ec);
    if (self.empty())
        self = fs::weakly_canonical(argv[0], ec);
    g_root = self.parent_path().parent_path().parent_path(); // .../virtual_board/bin/test_e2e -> project folder
    for (const fs::path &needed : {camera_program("sender"), camera_program("make_synthetic_video"), camera_program("tune_thresholds"),
                                   g_root / "virtual_board" / "bin" / "virtual_board"})
    {
        if (!fs::exists(needed))
        {
            std::fprintf(stderr, "%s is missing. Run ./build_cpp.sh first.\n", needed.c_str());
            return 2;
        }
    }
    signal(SIGPIPE, SIG_IGN);

    char tmp_template[] = "/tmp/test_e2e_XXXXXX";
    fs::path tmp = mkdtemp(tmp_template);
    int failed = 0;
    for (int run = 1; run <= runs; run++)
    {
        for (const char *name : {"keyboard", "modes", "video"})
        {
            if (!only.empty() && only != name)
                continue;
            double t = seconds_now();
            Outcome o = (std::string(name) == "keyboard") ? run_keyboard() : (std::string(name) == "modes") ? run_modes()
                                                                                                            : run_video(tmp);
            std::string label = std::string(name) + " run " + std::to_string(run) + "/" + std::to_string(runs);
            if (!o.problems.empty())
            {
                failed++;
                std::printf("FAIL: %s\n", label.c_str());
                for (const std::string &p : o.problems)
                    std::printf("    %s\n", p.c_str());
            }
            else
            {
                std::printf("PASS: %s: %s (%.0f s)\n", label.c_str(), o.summary.c_str(), seconds_now() - t);
            }
            std::fflush(stdout);
        }
    }
    fs::remove_all(tmp, ec);
    if (failed == 0)
        std::printf("ALL OK\n");
    else
        std::printf("%d FAILED\n", failed);
    return failed == 0 ? 0 : 1;
}
