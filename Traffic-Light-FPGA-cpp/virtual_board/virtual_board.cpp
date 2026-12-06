// Virtual Tang Nano 20K: the real traffic_top design, simulated in real time, with a serial port and a web page.
//
//     virtual_board/bin/virtual_board
//     camera/bin/sender --port socket://localhost:7777          (or the /dev/pts/N path it prints)
//     open http://localhost:8080
//
// What runs: src/traffic_top.sv (+ uart_rx, watchdog, traffic_fsm), compiled by Verilator into a program
// (harness.cpp). That is the same design that goes into the FPGA. Bytes written to the virtual serial port become
// real serial waveforms on its Uart_Rx pin. The six output pins are shown as the board's six LEDs and as a
// traffic-light drawing in the browser.
//
// Speed: simulating the full 27 MHz in real time needs a fast computer. By default the virtual board runs the
// clock and the baud rate 100 times slower (270 kHz, 1152 baud). The design divides everything by its clock, so
// every duration in SECONDS is exactly the same as on the real board (greens of 4-10 s, watchdog 3 s, ...).
// Use --hz 27000000 --baud 115200 for the real numbers if your computer keeps up (it warns if it does not).
//
// Needs: verilator 5, g++, make (once, to build the simulation).
//
// How this file is organised:
//   1. building the simulation          build_harness()
//   2. the Board: what we know about it  struct Board  (fed by the lines the simulation prints)
//   3. the ways to talk to it           serial over TCP, a /dev/pts serial port, the page's own "camera"
//   4. the web server                   serve_web()
//   5. main()
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/file.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "json_lite.hpp"

namespace fs = std::filesystem;

// ------------------------------------------------------------------------------------------ constants
static const char *STATE_NAMES[] = {"all red (NS next)", "NS green", "NS yellow", "all red (EW next)", "EW green", "EW yellow",
                                    "pedestrians walk (after NS)", "pedestrians walk (after EW)", "night mode (flashing)"};
static const int STATE_COUNT = 9;
static const double WEB_PED_HOLD_SECONDS = 1.2;         // how long the page's pedestrian button is held in the byte stream (same as the sender)
static const int LED_PINS[] = {15, 16, 17, 18, 19, 20}; // LED0..LED5 on the Tang Nano 20K

// The timings of the design, read from its source (the parameter defaults), so the page's progress bar and the log
// text stay right if you change them. The values below are used if a line cannot be found.
struct DesignTimings
{
    int base_green_sec = 4, green_step_sec = 2, yellow_sec = 2, all_red_sec = 1, watchdog_sec = 3, walk_sec = 6, emergency_max_sec = 30;

    int green_ms(int level) const { return (base_green_sec + green_step_sec * level) * 1000; }
    int fixed_phase_ms(int state) const
    { // states 0 and 3 are all red, 2 and 5 are yellow, 6 and 7 are the walk phase, 8 (night) has no length
        if (state == 6 || state == 7)
            return walk_sec * 1000;
        if (state == 8)
            return 0;
        return (state == 0 || state == 3 ? all_red_sec : yellow_sec) * 1000;
    }
};

// Finds "parameter ... Name = 123" in a source file; returns -1 if there is no such line.
static int read_parameter(const fs::path &file, const std::string &name)
{
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line))
    {
        std::size_t parameter = line.find("parameter");
        std::size_t name_at = line.find(name, parameter == std::string::npos ? 0 : parameter);
        if (parameter == std::string::npos || name_at == std::string::npos)
            continue;
        std::size_t equals = line.find('=', name_at);
        if (equals == std::string::npos)
            continue;
        int value = std::atoi(line.c_str() + equals + 1);
        if (value > 0)
            return value;
    }
    return -1;
}

static DesignTimings read_design_timings(const fs::path &root)
{
    DesignTimings t;
    fs::path fsm = root / "src" / "traffic_fsm.sv";
    int v;
    if ((v = read_parameter(fsm, "Base_Green_Sec")) > 0)
        t.base_green_sec = v;
    if ((v = read_parameter(fsm, "Green_Step_Sec")) > 0)
        t.green_step_sec = v;
    if ((v = read_parameter(fsm, "Yellow_Sec")) > 0)
        t.yellow_sec = v;
    if ((v = read_parameter(fsm, "All_Red_Sec")) > 0)
        t.all_red_sec = v;
    if ((v = read_parameter(fsm, "Walk_Sec")) > 0)
        t.walk_sec = v;
    if ((v = read_parameter(fsm, "Emergency_Max_Sec")) > 0)
        t.emergency_max_sec = v;
    if ((v = read_parameter(root / "src" / "traffic_top.sv", "Watchdog_Sec")) > 0)
        t.watchdog_sec = v;
    return t;
}

static double seconds_now()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static std::string shell_quote(const std::string &text)
{
    std::string out = "'";
    for (char c : text)
        out += (c == '\'') ? std::string("'\\''") : std::string(1, c);
    return out + "'";
}

// ------------------------------------------------------------------------------------------ 1. building
struct Paths
{
    fs::path here; // the virtual_board folder
    fs::path root; // the project folder
};

static Paths find_paths(const char *argv0)
{
    std::error_code ignore;
    fs::path self = fs::read_symlink("/proc/self/exe", ignore); // Linux
    if (self.empty())
        self = fs::weakly_canonical(argv0, ignore); // otherwise: the path it was started with
    Paths p;
    p.here = self.parent_path().parent_path(); // .../virtual_board/bin/virtual_board -> .../virtual_board
    p.root = p.here.parent_path();
    return p;
}

// The harness needs Verilator 5 (Ubuntu 22.04 and older ship version 4, which fails with confusing errors).
static void check_verilator_version()
{
    FILE *pipe = popen("verilator --version 2>&1", "r");
    char text[200] = "";
    if (pipe)
    {
        if (!std::fgets(text, sizeof text, pipe))
            text[0] = 0;
        pclose(pipe);
    }
    int major = 0, minor = 0;
    if (std::sscanf(text, "Verilator %d.%d", &major, &minor) == 2 && major < 5)
    {
        std::fprintf(stderr, "Your verilator is version %d.%d, but the virtual board needs version 5 or newer (Ubuntu 24.04 has it; "
                             "on older systems install it from https://verilator.org/guide/latest/install.html).\n",
                     major, minor);
        std::exit(1);
    }
}

// Compiles the design + harness.cpp with Verilator (only when something changed). Returns the path of the program.
static std::string build_harness(const Paths &paths, long hz, long baud)
{
    std::vector<fs::path> sources;
    for (const char *name : {"traffic_top.sv", "uart_rx.sv", "watchdog.sv", "traffic_fsm.sv"})
        sources.push_back(paths.root / "src" / name);
    fs::path harness = paths.here / "harness.cpp";

    fs::path out = paths.here / "build" / ("hz" + std::to_string(hz) + "_b" + std::to_string(baud));
    fs::path exe = out / "vboard";

    std::error_code ec;
    fs::file_time_type newest = fs::last_write_time(harness, ec);
    for (const fs::path &s : sources)
        newest = std::max(newest, fs::last_write_time(s, ec));
    if (fs::exists(exe) && fs::last_write_time(exe, ec) >= newest)
        return exe.string();

    for (const char *tool : {"verilator", "g++", "make"})
    {
        std::string check = std::string("command -v ") + tool + " >/dev/null 2>&1";
        if (std::system(check.c_str()) != 0)
        {
            std::fprintf(stderr, "'%s' not found. The virtual board needs verilator (version 5), g++ and make to build the simulation once.\n", tool);
            std::exit(1);
        }
    }
    fs::create_directories(out);
    // Only one program may build into this folder at a time (e.g. the board and test_e2e started together):
    // the second waits here, and finds the finished program afterwards.
    int lock_fd = open((out / ".lock").c_str(), O_CREAT | O_RDWR, 0644);
    if (lock_fd >= 0 && flock(lock_fd, LOCK_EX) == 0)
    {
        if (fs::exists(exe) && fs::last_write_time(exe, ec) >= newest)
        {
            close(lock_fd);
            return exe.string();
        } // the other one finished it
    }
    check_verilator_version();
    std::printf("building the simulation of the design (once, about 10-60 s): clock %ld Hz, baud %ld ...\n", hz, baud);
    std::fflush(stdout);
    std::string command = "verilator --cc --exe --build -j 2 --public-flat-rw -Wno-fatal -Wno-lint -Wno-style --top-module traffic_top";
    command += " -GClock_Frequency=" + std::to_string(hz) + " -GBaud_Rate=" + std::to_string(baud);
    command += " -CFLAGS " + shell_quote("-O2 -DCLOCK_HZ=" + std::to_string(hz) + " -DBAUD=" + std::to_string(baud));
    command += " -Mdir " + shell_quote(out.string()) + " -o vboard";
    for (const fs::path &s : sources)
        command += " " + shell_quote(s.string());
    command += " " + shell_quote(harness.string());
    std::string log = (out / "build.log").string();
    command += " > " + shell_quote(log) + " 2>&1";
    int result = std::system(command.c_str());
    if (result != 0 || !fs::exists(exe))
    {
        std::fprintf(stderr, "building the simulation failed (needs verilator 5: 'verilator --version'; unusual --hz / --baud values can also fail). Last lines of %s:\n", log.c_str());
        std::string tail_command = "tail -n 25 " + shell_quote(log);
        if (std::system(tail_command.c_str()) != 0)
        {
        }
        std::exit(1);
    }
    if (lock_fd >= 0)
        close(lock_fd); // lets a waiting program go on
    return exe.string();
}

// ------------------------------------------------------------------------------------------ 2. the Board
struct Event
{
    char kind;                            // 'P' pins changed, 'S' internal state changed, 'R' a byte was received
    long long ms;                         // simulated time
    int a = 0, b = 0, c = 0, d = 0;       // P: a = pins.  S: a = ns level, b = ew level, c = lost, d = state.  R: a = byte
    int modes = 0, walk = 0, pending = 0; // S: mode flags (emergency<<3 | emergency_EW<<2 | night<<1 | button), Walk output, a press is waiting
};

struct Board
{
    long hz = 0, baud = 0;

    std::mutex lock;              // protects every field below
    std::vector<Event> events;    // every event the simulation printed (older ones are dropped)
    long long first_index = 0;    // index of events[0]
    std::vector<std::string> log; // human-readable lines for the page
    int pins = -1;                // -1 = unknown yet
    int ns_level = 1, ew_level = 1, lost = 1, state = 0;
    int modes = 0, walk = 0, pending = 0; // as in Event
    long long phase_start_ms = 0;
    int phase_len_ms = 1000;
    DesignTimings timings;
    long long rx_count = 0;
    int rx_last = -1;
    long long rx_last_ms = -1;
    bool lag = false;      // behind real time right now
    bool lag_ever = false; // was behind at any time since the start (the end-to-end test fails on this)
    double t0 = -1;        // wall-clock moment the simulation started (-1 = not yet)
    long long sim_ms = 0;
    std::string pty_path;
    int tcp_port = 0;
    int clients = 0;
    bool web_on = false; // the page's own camera
    int web_ns = 0, web_ew = 0;
    bool web_night = false;
    int web_emergency = -1;   // -1 none, 0 = NS, 1 = EW
    double web_ped_until = 0; // seconds_now() time until which the button counts as held

    // The byte the page's own camera sends now (call with the lock held). Same format as camera/sender.
    int web_byte() const
    {
        int byte = ((web_ns & 3) << 2) | (web_ew & 3);
        if (seconds_now() < web_ped_until)
            byte |= 0x10;
        if (web_night)
            byte |= 0x20;
        if (web_emergency >= 0)
            byte |= 0x80 | (web_emergency == 1 ? 0x40 : 0);
        return byte;
    }

    int to_simulation_fd = -1; // we write the serial bytes here
    std::mutex send_lock;      // one writer at a time

    // ---- talking to the simulation
    void write_bytes(const char *data, std::size_t length)
    {
        std::lock_guard<std::mutex> guard(send_lock);
        std::size_t done = 0;
        while (done < length)
        {
            ssize_t n = ::write(to_simulation_fd, data + done, length - done);
            if (n <= 0)
                return; // the simulation is gone: nothing to do
            done += static_cast<std::size_t>(n);
        }
    }
    void write_byte(int value)
    {
        char c = static_cast<char>(value);
        write_bytes(&c, 1);
    }

    // ---- views (call with the lock held)
    static char pick(int lit, int hi, int mid, int lo)
    {
        if ((lit >> hi) & 1)
            return 'R';
        if ((lit >> mid) & 1)
            return 'Y';
        if ((lit >> lo) & 1)
            return 'G';
        return '-'; // nothing lit: the dark half of night-mode flashing
    }
    // The pins are active-low: 0 = lit. Returns the colour letters for NS and EW.
    void lamps(char &ns, char &ew) const
    {
        if (pins < 0)
        {
            ns = ew = '?';
            return;
        }
        int lit = ~pins & 0x3F;
        ns = pick(lit, 5, 4, 3);
        ew = pick(lit, 2, 1, 0);
    }
    static const char *colour_name(char letter)
    {
        return letter == 'R' ? "red" : letter == 'Y' ? "yellow"
                                   : letter == 'G'   ? "green"
                                   : letter == '-'   ? "off"
                                                     : "?";
    }
    std::string lamp_text() const
    {
        char ns, ew;
        lamps(ns, ew);
        char text[64];
        std::snprintf(text, sizeof text, "NS %-6s EW %-6s", colour_name(ns), colour_name(ew));
        return text;
    }

    void add_log(const std::string &text)
    {
        log.push_back(text);
        while (log.size() > 60)
            log.erase(log.begin());
    }
    void add_event(const Event &e)
    {
        events.push_back(e);
        if (events.size() > 20000)
        {
            std::size_t drop = events.size() - 15000;
            events.erase(events.begin(), events.begin() + static_cast<long>(drop));
            first_index += static_cast<long long>(drop);
        }
    }

    // Log lines for the special modes (called with the lock held, before the new values are stored).
    void log_mode_changes(long long ms, int modes_now, int walk_now, int pending_now, int st)
    {
        char text[160];
        auto say = [&](const std::string &what)
        {
            std::snprintf(text, sizeof text, "%7.2f s  %s", ms / 1000.0, what.c_str());
            add_log(text);
        };
        if ((modes_now & 8) != (modes & 8) || ((modes_now & 8) && (modes_now & 4) != (modes & 4)))
            say((modes_now & 8) ? ((modes_now & 4) ? "emergency vehicle on EW: EW gets the green as fast as it is safe" : "emergency vehicle on NS: NS gets the green as fast as it is safe")
                                : "emergency vehicle gone: normal sequence again");
        if ((modes_now & 2) != (modes & 2))
            say((modes_now & 2) ? "night mode requested (it starts at the next all-red)" : "night mode off (back to normal through all-red)");
        if (pending_now && !pending)
            say("pedestrian button pressed: walk phase after the next yellow");
        if (walk_now != walk)
            say(walk_now ? "walk phase: both roads red, pedestrians may cross" : "walk phase over");
        if (st == 8 && state != 8)
            say("night mode: NS flashing yellow, EW flashing red");
    }

    // ---- parse one line the simulation printed (see harness.cpp for the format). Returns the log line to print, if any.
    std::string handle_line(const std::string &line)
    {
        std::istringstream in(line);
        std::string word;
        if (!(in >> word))
            return "";
        std::lock_guard<std::mutex> guard(lock);
        char buffer[256];
        if (word == "H")
        {
            t0 = seconds_now();
            return "";
        }
        long long ms;
        if (word == "W")
        {
            std::string what;
            in >> ms >> what;
            if (what == "ok")
            {
                lag = false;
                add_log("the simulation caught up with real time again");
            }
            else
            {
                lag = true;
                lag_ever = true;
                add_log("WARNING: this computer cannot simulate the board in real time at this clock speed; use a lower --hz");
            }
            return log.back();
        }
        in >> ms;
        sim_ms = ms;
        if (word == "P")
        {
            std::string hex;
            in >> hex;
            pins = static_cast<int>(std::strtol(hex.c_str(), nullptr, 16));
            add_event({'P', ms, pins});
            std::snprintf(buffer, sizeof buffer, "%7.2f s  %s  (NS level %d, EW level %d%s)", ms / 1000.0, lamp_text().c_str(), ns_level, ew_level,
                          lost ? ", camera lost" : "");
            add_log(buffer);
            return log.back();
        }
        if (word == "S")
        {
            int ns, ew, lost_now, st, modes_now = 0, walk_now = 0, pending_now = 0;
            in >> ns >> ew >> lost_now >> st >> modes_now >> walk_now >> pending_now;
            if (st != state)
            {
                if (st == 1 || st == 4)
                {
                    int level = (st == 1) ? ns_level : ew_level; // level in force just before this edge
                    phase_start_ms = ms;
                    phase_len_ms = timings.green_ms(level);
                }
                else
                {
                    phase_start_ms = ms;
                    phase_len_ms = timings.fixed_phase_ms(st);
                }
            }
            if (lost_now != lost)
            {
                std::string what = lost_now ? "watchdog: no valid byte for " + std::to_string(timings.watchdog_sec) + " s, fallback to level 1 (fixed " +
                                                  std::to_string(timings.green_ms(1) / 1000) + " s greens)"
                                            : std::string("camera data is back, using its levels");
                std::snprintf(buffer, sizeof buffer, "%7.2f s  %s", ms / 1000.0, what.c_str()); // (.c_str(): a std::string must never be passed to %s directly)
                add_log(buffer);
            }
            log_mode_changes(ms, modes_now, walk_now, pending_now, st);
            ns_level = ns;
            ew_level = ew;
            lost = lost_now;
            state = st;
            modes = modes_now;
            walk = walk_now;
            pending = pending_now;
            Event event{'S', ms, ns, ew, lost_now, st};
            event.modes = modes_now;
            event.walk = walk_now;
            event.pending = pending_now;
            add_event(event);
            return "";
        }
        if (word == "R")
        {
            std::string hex;
            in >> hex;
            rx_count++;
            rx_last = static_cast<int>(std::strtol(hex.c_str(), nullptr, 16));
            rx_last_ms = ms;
            add_event({'R', ms, rx_last});
            bool garbage = (rx_last & 0x40) && !(rx_last & 0x80); // road bit without the emergency bit: the design throws it away
            std::string extras;
            if (rx_last & 0x80)
                extras += (rx_last & 0x40) ? ", emergency EW" : ", emergency NS";
            if (rx_last & 0x20)
                extras += ", night";
            if (rx_last & 0x10)
                extras += ", pedestrian button";
            std::snprintf(buffer, sizeof buffer, "%7.2f s  board received 0x%02X  (NS %d, EW %d%s)", ms / 1000.0, rx_last, (rx_last >> 2) & 3, rx_last & 3,
                          garbage ? ", invalid combination: ignored" : extras.c_str());
            add_log(buffer);
        }
        return "";
    }

    // ---- JSON answers for the web page and the tests
    std::string snapshot_json()
    {
        std::lock_guard<std::mutex> guard(lock);
        long long now_ms = (t0 >= 0) ? static_cast<long long>((seconds_now() - t0) * 1000) : 0;
        long long elapsed = std::max(0LL, now_ms - phase_start_ms);
        char ns, ew;
        lamps(ns, ew);
        auto number_or_null = [](long long value, bool known)
        { return known ? std::to_string(value) : std::string("null"); };

        std::ostringstream o;
        o << "{\"hz\":" << hz << ",\"baud\":" << baud << ",\"lag\":" << (lag ? "true" : "false") << ",\"lag_ever\":" << (lag_ever ? "true" : "false")
          << ",\"now_ms\":" << now_ms << ",\"sim_ms\":" << sim_ms << ",\"pins\":" << number_or_null(pins, pins >= 0);
        o << ",\"leds\":[";
        if (pins >= 0)
            for (int i = 0; i < 6; i++)
                o << (i ? "," : "") << (((~pins >> (5 - i)) & 1) ? "true" : "false");
        o << "],\"led_pins\":[";
        for (int i = 0; i < 6; i++)
            o << (i ? "," : "") << LED_PINS[i];
        o << "],\"ns\":\"" << ns << "\",\"ew\":\"" << ew << "\",\"ns_level\":" << ns_level << ",\"ew_level\":" << ew_level
          << ",\"lost\":" << (lost ? "true" : "false") << ",\"state\":" << state << ",\"state_name\":"
          << jl::json_escape(state >= 0 && state < STATE_COUNT ? STATE_NAMES[state] : "?");
        long long shown = std::min<long long>(elapsed, phase_len_ms);
        o << ",\"phase\":{\"len_ms\":" << phase_len_ms << ",\"elapsed_ms\":" << shown << ",\"remaining_ms\":" << std::max<long long>(0, phase_len_ms - elapsed) << "}";
        o << ",\"modes\":{\"emergency\":" << ((modes & 8) ? "true" : "false") << ",\"emergency_ew\":" << ((modes & 4) ? "true" : "false")
          << ",\"night\":" << ((modes & 2) ? "true" : "false") << ",\"ped_button\":" << ((modes & 1) ? "true" : "false")
          << ",\"walk\":" << (walk ? "true" : "false") << ",\"ped_waiting\":" << (pending ? "true" : "false")
          << ",\"emergency_max_ms\":" << timings.emergency_max_sec * 1000 << ",\"walk_ms\":" << timings.walk_sec * 1000 << "}";
        o << ",\"timings\":{\"green_ms\":[";
        for (int i = 0; i < 4; i++)
            o << (i ? "," : "") << timings.green_ms(i);
        o << "],\"yellow_ms\":" << timings.yellow_sec * 1000 << ",\"all_red_ms\":" << timings.all_red_sec * 1000 << ",\"watchdog_ms\":" << timings.watchdog_sec * 1000 << "}";
        o << ",\"rx\":{\"count\":" << rx_count << ",\"last\":" << number_or_null(rx_last, rx_last >= 0) << ",\"age_ms\":"
          << number_or_null(std::max(0LL, now_ms - rx_last_ms), rx_last_ms >= 0) << "}";
        o << ",\"serial\":{\"pty\":" << (pty_path.empty() ? std::string("null") : jl::json_escape(pty_path)) << ",\"tcp\":"
          << (tcp_port ? std::to_string(tcp_port) : std::string("null")) << ",\"clients\":" << clients << "}";
        o << ",\"web\":{\"on\":" << (web_on ? "true" : "false") << ",\"ns\":" << web_ns << ",\"ew\":" << web_ew << ",\"night\":" << (web_night ? "true" : "false")
          << ",\"emergency\":" << (web_emergency < 0 ? "\"off\"" : web_emergency == 0 ? "\"ns\""
                                                                                      : "\"ew\"")
          << "}";
        o << ",\"log\":[";
        std::size_t first = log.size() > 14 ? log.size() - 14 : 0;
        for (std::size_t i = first; i < log.size(); i++)
            o << (i > first ? "," : "") << jl::json_escape(log[i]);
        o << "]}";
        return o.str();
    }

    std::string events_json(long long since)
    {
        std::lock_guard<std::mutex> guard(lock);
        long long start = std::max(since, first_index) - first_index;
        std::ostringstream o;
        o << "{\"next\":" << (first_index + static_cast<long long>(events.size())) << ",\"events\":[";
        for (std::size_t i = static_cast<std::size_t>(start); i < events.size(); i++)
        {
            const Event &e = events[i];
            if (i > static_cast<std::size_t>(start))
                o << ",";
            if (e.kind == 'P')
                o << "{\"k\":\"P\",\"ms\":" << e.ms << ",\"pins\":" << e.a << "}";
            else if (e.kind == 'S')
                o << "{\"k\":\"S\",\"ms\":" << e.ms << ",\"ns\":" << e.a << ",\"ew\":" << e.b << ",\"lost\":" << e.c << ",\"state\":" << e.d << ",\"modes\":" << e.modes << ",\"walk\":" << e.walk << ",\"pending\":" << e.pending << "}";
            else
                o << "{\"k\":\"R\",\"ms\":" << e.ms << ",\"byte\":" << e.a << "}";
        }
        o << "]}";
        return o.str();
    }
};

static Board board;
static std::atomic<bool> g_stop{false}; // set by Ctrl+C / kill
static pid_t g_simulation_pid = -1;

// Reads what the simulation prints, line by line, until it stops.
static void read_simulation_output(int fd)
{
    FILE *in = fdopen(fd, "r");
    char *line = nullptr;
    std::size_t capacity = 0;
    while (getline(&line, &capacity, in) > 0)
    {
        std::string text(line);
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
            text.pop_back();
        std::string to_print = board.handle_line(text);
        if (!to_print.empty())
        {
            std::printf("%s\n", to_print.c_str());
            std::fflush(stdout);
        }
    }
    int status = 0;
    waitpid(g_simulation_pid, &status, 0);
    if (g_stop)
        return; // we are shutting down ourselves: no message
    std::printf("the simulation stopped (exit code %d)\n", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    std::fflush(stdout);
    std::_Exit(1);
}

// ------------------------------------------------------------------------------------------ 3. serial ports
static int listen_on(int port, const char *what, const char *option, bool all_interfaces = false)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(all_interfaces ? INADDR_ANY : INADDR_LOOPBACK); // normally this computer only
    address.sin_port = htons(static_cast<uint16_t>(port));
    if (bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof address) != 0 || listen(fd, 8) != 0)
    {
        std::fprintf(stderr, "cannot listen on %s %d (%s). Another virtual board running? Use %s.\n", what, port, std::strerror(errno), option);
        std::exit(1);
    }
    return fd;
}

// The sender connects here ("socket://localhost:7777"): every byte it writes goes to the simulated chip.
static void handle_serial_client(int fd)
{
    {
        std::lock_guard<std::mutex> guard(board.lock);
        board.clients++;
    }
    char buffer[256];
    for (;;)
    {
        ssize_t n = recv(fd, buffer, sizeof buffer, 0);
        if (n <= 0)
            break;
        board.write_bytes(buffer, static_cast<std::size_t>(n));
    }
    close(fd);
    std::lock_guard<std::mutex> guard(board.lock);
    board.clients--;
}

static void serve_serial_over_tcp(int listener)
{
    for (;;)
    {
        int client = accept(listener, nullptr, nullptr);
        if (client < 0)
            continue;
        std::thread(handle_serial_client, client).detach();
    }
}

// A /dev/pts/N "serial port": a pseudo terminal. Whatever is written to it goes to the simulated chip.
static void serve_pty(int master, int slave)
{
    (void)slave; // never closed on purpose: keeping the slave side open stops errors when a client closes its copy
    char buffer[256];
    for (;;)
    {
        pollfd p{master, POLLIN, 0};
        if (poll(&p, 1, 200) <= 0)
            continue;
        ssize_t n = read(master, buffer, sizeof buffer);
        if (n > 0)
            board.write_bytes(buffer, static_cast<std::size_t>(n));
        else
            usleep(50000);
    }
}

static bool start_pty()
{
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0)
        return false;
    const char *name = ptsname(master);
    if (!name)
        return false;
    int slave = open(name, O_RDWR | O_NOCTTY);
    if (slave < 0)
        return false;
    termios tio{};
    tcgetattr(slave, &tio);
    cfmakeraw(&tio); // raw: bytes must arrive unchanged
    tcsetattr(slave, TCSANOW, &tio);
    board.pty_path = name;
    std::thread(serve_pty, master, slave).detach();
    return true;
}

// The page's own "camera": resends the chosen levels every 0.5 s while switched on (like the sender does).
static void run_web_camera()
{
    for (;;)
    {
        usleep(500000);
        int byte = -1;
        {
            std::lock_guard<std::mutex> guard(board.lock);
            if (board.web_on)
                byte = board.web_byte();
        }
        if (byte >= 0)
            board.write_byte(byte);
    }
}

// ------------------------------------------------------------------------------------------ 4. web server
static std::string read_file(const fs::path &path)
{
    std::ifstream f(path, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

static void send_response(int fd, int code, const char *type, const std::string &body)
{
    const char *reason = code == 200 ? "OK" : code == 404 ? "Not Found"
                                          : code == 503   ? "Service Unavailable"
                                                          : "Bad Request";
    std::string head = std::string("HTTP/1.1 ") + std::to_string(code) + " " + reason + "\r\nContent-Type: " + type +
                       "\r\nCache-Control: no-store\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n";
    std::string all = head + body;
    std::size_t done = 0;
    while (done < all.size())
    {
        ssize_t n = send(fd, all.data() + done, all.size() - done, MSG_NOSIGNAL);
        if (n <= 0)
            return;
        done += static_cast<std::size_t>(n);
    }
}

static std::map<std::string, std::string> parse_query(const std::string &query)
{
    std::map<std::string, std::string> values;
    std::istringstream in(query);
    std::string pair;
    while (std::getline(in, pair, '&'))
    {
        std::size_t equals = pair.find('=');
        if (equals == std::string::npos)
            values[pair] = "";
        else
            values[pair.substr(0, equals)] = pair.substr(equals + 1);
    }
    return values;
}

static int clamp_level(const std::string &text, int fallback)
{
    if (text.empty())
        return fallback;
    int value = std::stoi(text);
    return std::max(0, std::min(3, value));
}

static void handle_web_client(int fd, fs::path page)
{
    timeval timeout{5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    std::string request;
    char buffer[2048];
    while (request.find("\r\n\r\n") == std::string::npos && request.size() < 16384)
    {
        ssize_t n = recv(fd, buffer, sizeof buffer, 0);
        if (n <= 0)
            break;
        request.append(buffer, static_cast<std::size_t>(n));
    }
    // first line:  GET /path?query HTTP/1.1
    std::istringstream first(request.substr(0, request.find("\r\n")));
    std::string method, target;
    first >> method >> target;
    std::string path = target.substr(0, target.find('?'));
    std::string query = target.find('?') == std::string::npos ? "" : target.substr(target.find('?') + 1);
    std::map<std::string, std::string> q = parse_query(query);

    try
    {
        if (method != "GET")
        {
            send_response(fd, 400, "application/json", "{\"error\":\"only GET\"}");
        }
        else if (path == "/" || path == "/index.html")
        {
            send_response(fd, 200, "text/html; charset=utf-8", read_file(page));
        }
        else if (path == "/state")
        {
            send_response(fd, 200, "application/json", board.snapshot_json());
        }
        else if (path == "/events")
        {
            send_response(fd, 200, "application/json", board.events_json(q.count("since") ? std::stoll(q["since"]) : 0));
        }
        else if (path == "/send")
        {
            int byte = -1;
            std::string answer;
            {
                std::lock_guard<std::mutex> guard(board.lock);
                if (q.count("stop"))
                {
                    board.web_on = false;
                    board.web_night = false; // the "camera" is off: all its switches go with it
                    board.web_emergency = -1;
                    board.web_ped_until = 0;
                }
                else
                {
                    int new_ns = clamp_level(q["ns"], board.web_ns); // parse both first: a bad value must change nothing
                    int new_ew = clamp_level(q["ew"], board.web_ew);
                    board.web_ns = new_ns;
                    board.web_ew = new_ew;
                    if (q.count("night"))
                        board.web_night = (q["night"] == "1" || q["night"] == "on");
                    if (q.count("em"))
                        board.web_emergency = (q["em"] == "ns") ? 0 : (q["em"] == "ew") ? 1
                                                                                        : -1;
                    if (q.count("ped"))
                        board.web_ped_until = seconds_now() + WEB_PED_HOLD_SECONDS; // one press, held for a moment
                    board.web_on = true;
                    byte = board.web_byte();
                }
                answer = std::string("{\"on\":") + (board.web_on ? "true" : "false") + ",\"ns\":" + std::to_string(board.web_ns) +
                         ",\"ew\":" + std::to_string(board.web_ew) + ",\"night\":" + (board.web_night ? "true" : "false") + ",\"emergency\":\"" +
                         (board.web_emergency < 0 ? "off" : board.web_emergency == 0 ? "ns"
                                                                                     : "ew") +
                         "\"}";
            }
            if (byte >= 0)
                board.write_byte(byte); // first byte at once, then every 0.5 s
            send_response(fd, 200, "application/json", answer);
        }
        else
        {
            send_response(fd, 404, "application/json", "{\"error\":\"not found\"}");
        }
    }
    catch (const std::exception &)
    {
        send_response(fd, 400, "application/json", "{\"error\":\"bad request\"}");
    }
    close(fd);
}

// ------------------------------------------------------------------------------------------ 5. main
// While the simulation is being compiled (first start only, 10-60 s) the web port already answers: the page says
// "compiling" and refreshes itself, and the data addresses answer 503 {"building":true}.
static std::atomic<bool> g_building{false};

static void serve_while_building(int web_listener)
{
    const std::string waiting_page =
        "<!doctype html><meta charset=utf-8><meta http-equiv=refresh content=2><title>Virtual board</title>"
        "<body style='font:20px sans-serif;background:#111;color:#eee;text-align:center;padding-top:20vh'>"
        "Compiling the simulated chip (first start only, up to a minute)...<br><small>this page refreshes by itself</small></body>";
    while (g_building)
    {
        pollfd waiting{web_listener, POLLIN, 0};
        if (poll(&waiting, 1, 100) <= 0)
            continue;
        int client = accept(web_listener, nullptr, nullptr);
        if (client < 0)
            continue;
        char buffer[1024];
        ssize_t n = recv(client, buffer, sizeof buffer - 1, 0);
        std::string request = n > 0 ? std::string(buffer, static_cast<std::size_t>(n)) : "";
        bool wants_page = request.compare(0, 6, "GET / ") == 0 || request.compare(0, 11, "GET /index.") == 0;
        if (wants_page)
            send_response(client, 200, "text/html; charset=utf-8", waiting_page);
        else
            send_response(client, 503, "application/json", "{\"building\":true}");
        close(client);
    }
}

static void on_stop_signal(int) { g_stop = true; }

static const char *USAGE =
    "Usage: virtual_board [--hz N] [--baud N] [--web-port N] [--tcp-port N] [--no-pty] [--open] [--listen-all]\n"
    "  --hz N        simulated clock in Hz (real board: 27000000). Default 270000\n"
    "  --baud N      baud rate matching --hz (real: 115200). Default 1152. --hz / --baud must be at least 16\n"
    "  --web-port N  port of the web page (default 8080)\n"
    "  --tcp-port N  port for sender --port socket://localhost:N (default 7777)\n"
    "  --no-pty      do not create a /dev/pts serial port\n"
    "  --open        open the web page in the browser\n"
    "  --listen-all  let other devices on your network open the web page (default: this computer only)\n";

[[noreturn]] static void usage_error(const std::string &why)
{
    std::fprintf(stderr, "virtual_board: %s\n\n%s", why.c_str(), USAGE);
    std::exit(2);
}

// A whole-number option value: rejects "12abc" and out-of-range numbers, which std::stol would accept or wrap.
static long parse_whole_number(const std::string &option, const char *text)
{
    char *end = nullptr;
    errno = 0;
    long v = std::strtol(text, &end, 10);
    if (end == text || *end != 0 || errno != 0)
        usage_error(option + ": not a whole number: " + text);
    return v;
}

int main(int argc, char **argv)
{
    long hz = 270000, baud = 1152;
    int web_port = 8080, tcp_port = 7777;
    bool listen_all = false;
    bool use_pty = true, open_browser = false;
    for (int i = 1; i < argc; i++)
    {
        std::string a = argv[i];
        auto value = [&]() -> long
        {
            if (i + 1 >= argc)
                usage_error(a + " needs a value");
            return parse_whole_number(a, argv[++i]);
        };
        if (a == "--hz")
            hz = value();
        else if (a == "--baud")
            baud = value();
        else if (a == "--listen-all")
            listen_all = true;
        else if (a == "--web-port")
            web_port = static_cast<int>(value());
        else if (a == "--tcp-port")
            tcp_port = static_cast<int>(value());
        else if (a == "--no-pty")
            use_pty = false;
        else if (a == "--open")
            open_browser = true;
        else if (a == "-h" || a == "--help")
        {
            std::fputs(USAGE, stdout);
            return 0;
        }
        else
            usage_error("unknown option " + a);
    }
    if (baud < 1 || hz < 1 || hz > 1000000000L || hz / baud < 16)
        usage_error("--hz and --baud must give at least 16 clock cycles per bit (hz / baud >= 16), with hz at most 1000000000");
    if (web_port < 1 || web_port > 65535 || tcp_port < 1 || tcp_port > 65535)
        usage_error("ports must be between 1 and 65535");
    if (web_port == tcp_port)
        usage_error("--web-port and --tcp-port must be different");

    Paths paths = find_paths(argv[0]);
    board.timings = read_design_timings(paths.root);
    signal(SIGPIPE, SIG_IGN);
    int web_listener = listen_on(web_port, "web port", "--web-port", listen_all); // open first: the page can say "compiling" meanwhile
    g_building = true;
    std::thread building_page(serve_while_building, web_listener);
    std::string exe = build_harness(paths, hz, baud);
    g_building = false;
    building_page.join();

    // start the simulation with two pipes: one for the serial bytes we send, one for the lines it prints
    int to_child[2], from_child[2];
    if (pipe(to_child) != 0 || pipe(from_child) != 0)
    {
        std::perror("pipe");
        return 1;
    }
    g_simulation_pid = fork();
    if (g_simulation_pid == 0)
    {
        dup2(to_child[0], 0);
        dup2(from_child[1], 1);
        close(to_child[0]);
        close(to_child[1]);
        close(from_child[0]);
        close(from_child[1]);
        // The simulation must not inherit our other open files, above all the web port: it would keep the port occupied
        // for as long as it lives, even after this program was killed.
        for (int fd = 3; fd < 256; fd++)
            close(fd);
        execl(exe.c_str(), exe.c_str(), static_cast<char *>(nullptr));
        std::perror("could not start the simulation");
        _exit(127);
    }
    close(to_child[0]);
    close(from_child[1]);
    board.hz = hz;
    board.baud = baud;
    board.to_simulation_fd = to_child[1];

    // open the two ports and the web server before starting any thread, so a "port in use" error stops us cleanly
    int tcp_listener = listen_on(tcp_port, "TCP port", "--tcp-port");
    board.tcp_port = tcp_port;

    // Ctrl+C / kill: only the main thread handles it (the other threads block the signals)
    sigset_t stop_signals;
    sigemptyset(&stop_signals);
    sigaddset(&stop_signals, SIGINT);
    sigaddset(&stop_signals, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &stop_signals, nullptr);

    std::thread(read_simulation_output, from_child[0]).detach();
    std::thread(serve_serial_over_tcp, tcp_listener).detach();
    std::thread(run_web_camera).detach();
    if (use_pty)
        start_pty();

    struct sigaction sa{};
    sa.sa_handler = on_stop_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    pthread_sigmask(SIG_UNBLOCK, &stop_signals, nullptr);

    usleep(300000);
    std::printf("virtual Tang Nano 20K running (clock %ld Hz, baud %ld; times in seconds are the same as the real board)\n", hz, baud);
    std::printf("  web page : http://localhost:%d%s\n", web_port, listen_all ? "   (also reachable from other devices on your network: anyone there can press the buttons)" : "");
    std::printf("  serial   : socket://localhost:%d%s%s\n", tcp_port, board.pty_path.empty() ? "" : "   or   ", board.pty_path.c_str());
    std::printf("  try      : camera/bin/sender --fake --port socket://localhost:%d\n", tcp_port);
    std::printf("  Ctrl+C to stop\n\n");
    std::fflush(stdout);
    if (open_browser)
    {
#ifdef __APPLE__
        std::string open_command = "open http://localhost:" + std::to_string(web_port) + " >/dev/null 2>&1 &";
#else
        std::string open_command = "xdg-open http://localhost:" + std::to_string(web_port) + " >/dev/null 2>&1 &";
#endif
        if (std::system(open_command.c_str()) != 0)
        {
        }
    }

    fs::path page = paths.here / "web" / "index.html";
    while (!g_stop)
    { // look for a visitor 5 times a second, so Ctrl+C is noticed quickly
        pollfd waiting{web_listener, POLLIN, 0};
        if (poll(&waiting, 1, 200) <= 0)
            continue;
        int client = accept(web_listener, nullptr, nullptr);
        if (client < 0)
            continue;
        std::thread(handle_web_client, client, page).detach();
    }
    kill(g_simulation_pid, SIGKILL);
    // Leave without the normal program shutdown: other threads are still using the board's data, and destroying it
    // underneath them is undefined (it can crash on Ctrl+C). The operating system cleans up.
    std::fflush(stdout);
    std::_Exit(0);
}
