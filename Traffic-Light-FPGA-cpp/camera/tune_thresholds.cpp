// Finds good --thresholds for sender from a recorded video, without a board or a live camera.
//
// It runs the SAME motion measurement as sender (ZoneMeter) over the video, as fast as the computer
// can read it, then shows how much "movement" each zone had, second by second, and suggests thresholds.
//
// Record a clip of your real setup first (same camera position and lighting as the demo, 30-60 s, start
// with the table EMPTY for the first few seconds because the background model learns it). Then pick ONE way
// to tell the tool what the clip contains:
//
//   A) --idle A B   --busy A B     seconds of the clip where the scene is empty / as busy as you ever want
//                                  to count as the top level. Example:  --idle 3 9 --busy 20 30
//   B) --truth file.csv            a CSV with columns  second,ns_cars,ew_cars  (what is really moving in each
//                                  zone, second by second). The tool also reports how often the levels are
//                                  right. make_synthetic_video writes such a file next to its video.
//   C) neither                     just print the timeline and the numbers, to choose by eye.
//
//     tune_thresholds clip.avi --idle 3 9 --busy 20 30
//     tune_thresholds synthetic.avi --truth synthetic.truth.csv
//     tune_thresholds clip.avi --thresholds 0.01 0.04 0.10     # judge the current values
//
// Then run:  sender --thresholds T1 T2 T3 ...  with the printed numbers.
#include <algorithm>
#include <charconv>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/videoio.hpp>

#include "camera_common.hpp"

using namespace cam;

static const double MIN_T1 = 0.002; // smallest sensible first threshold (fraction of the zone that moves)
static const double SETTLE_S = 1.0; // ignore this long after a change in the scene (smoothing needs a moment to catch up)

struct Row
{
    double t, ns, ew;
};

[[noreturn]] static void die(const std::string &message)
{
    std::cerr << message << std::endl;
    std::exit(1);
}

static std::string fmt(const char *format, ...) __attribute__((format(printf, 1, 2)));
static std::string fmt(const char *format, ...)
{
    char buffer[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof buffer, format, args);
    va_end(args);
    return buffer;
}

// ---------------------------------------------------------------------------------------- measuring
// Returns the fps and a row (time_s, ns_fraction, ew_fraction) for every frame after the warm-up.
static std::pair<double, std::vector<Row>> measure(const std::string &path, double learning_rate)
{
    cv::VideoCapture cap(path);
    if (!cap.isOpened())
        die("Could not open video: " + path);
    double fps = cap.get(cv::CAP_PROP_FPS);
    if (fps <= 0)
        fps = 30.0;
    ZoneMeter meter(learning_rate);
    std::vector<Row> rows;
    int n = 0;
    for (;;)
    {
        cv::Mat frame;
        if (!cap.read(frame) || frame.empty())
            break;
        meter.update(frame);
        if (!meter.warming_up())
            rows.push_back({n / fps, meter.smooth[0], meter.smooth[1]});
        n++;
    }
    cap.release();
    if (rows.empty())
        die(fmt("The video is shorter than the %d-frame warm-up.", WARMUP_FRAMES));
    return {fps, rows};
}

// ---------------------------------------------------------------------------------------- truth file
using Truth = std::map<int, std::pair<int, int>>; // second -> (ns cars, ew cars)

static std::vector<std::string> split_commas(const std::string &line)
{
    std::vector<std::string> parts;
    std::string part;
    std::istringstream in(line);
    while (std::getline(in, part, ','))
        parts.push_back(part);
    return parts;
}

static Truth read_truth(const std::string &path)
{
    std::ifstream f(path);
    if (!f)
        die("Could not open the truth file: " + path);
    std::string header;
    std::getline(f, header);
    std::vector<std::string> names = split_commas(header);
    auto column = [&](const std::string &name)
    {
        for (std::size_t i = 0; i < names.size(); i++)
        {
            std::string n = names[i];
            while (!n.empty() && (n.back() == '\r' || n.back() == ' '))
                n.pop_back();
            if (n == name)
                return static_cast<int>(i);
        }
        die("The truth file needs the columns second,ns_cars,ew_cars (missing: " + name + ")");
    };
    int c_second = column("second"), c_ns = column("ns_cars"), c_ew = column("ew_cars");
    Truth truth;
    std::string line;
    while (std::getline(f, line))
    {
        if (line.empty() || line == "\r")
            continue;
        std::vector<std::string> v = split_commas(line);
        int need = std::max({c_second, c_ns, c_ew});
        if (static_cast<int>(v.size()) <= need)
            die("Bad line in the truth file: " + line);
        try
        {
            truth[std::stoi(v[c_second])] = {std::stoi(v[c_ns]), std::stoi(v[c_ew])};
        }
        catch (const std::exception &)
        {
            die("Bad number in the truth file: " + line);
        }
    }
    return truth;
}

// True if the scene at time t has not changed during the last SETTLE_S seconds (and the truth covers it).
static bool settled(const Truth &truth, double t)
{
    int now = static_cast<int>(t);
    int before = static_cast<int>(std::max(t - SETTLE_S, 0.0));
    auto a = truth.find(now), b = truth.find(before);
    return a != truth.end() && b != truth.end() && a->second == b->second;
}

// ---------------------------------------------------------------------------------------- statistics
// Geometric mean: the 'middle' on a log scale, which suits fractions that grow by multiples.
static double geo(double a, double b) { return std::sqrt(std::max(a, 1e-6) * std::max(b, 1e-6)); }

// Percentile with linear interpolation between neighbours (the same as numpy.percentile).
static double percentile(std::vector<double> v, double q)
{
    std::sort(v.begin(), v.end());
    double position = (v.size() - 1) * q / 100.0;
    std::size_t lower = static_cast<std::size_t>(std::floor(position));
    std::size_t upper = static_cast<std::size_t>(std::ceil(position));
    return v[lower] + (v[upper] - v[lower]) * (position - lower);
}

// ---------------------------------------------------------------------------------------- suggestions
static std::vector<double> suggest_from_ranges(const std::vector<Row> &rows, double idle_a, double idle_b, double busy_a, double busy_b)
{
    std::vector<double> idle_vals, busy_vals;
    for (const Row &r : rows)
    {
        if (idle_a <= r.t && r.t < idle_b)
        {
            idle_vals.push_back(r.ns);
            idle_vals.push_back(r.ew);
        }
        if (busy_a <= r.t && r.t < busy_b)
        {
            busy_vals.push_back(r.ns);
            busy_vals.push_back(r.ew);
        }
    }
    if (idle_vals.empty() || busy_vals.empty())
        die(fmt("--idle / --busy ranges contain no frames (usable video time is %.1f s to %.1f s).", rows.front().t, rows.back().t));
    double floor_value = 0, top = 0;
    std::vector<double> t = thresholds_from_readings(idle_vals, busy_vals, floor_value, top); // the formula is shared with sender --calibrate
    std::printf("empty scene: highest reading %.4f   |   busy scene: typical reading %.4f\n", floor_value, top);
    return t;
}

// For each number of cars (0..3) collect the readings, then put each threshold between neighbouring classes.
static std::vector<double> suggest_from_truth(const std::vector<Row> &rows, const Truth &truth)
{
    std::vector<double> classes[4];
    for (const Row &r : rows)
    {
        if (!settled(truth, r.t))
            continue;
        auto cars = truth.at(static_cast<int>(r.t));
        classes[std::min(cars.first, 3)].push_back(r.ns);
        classes[std::min(cars.second, 3)].push_back(r.ew);
    }
    for (int k = 0; k < 4; k++)
    {
        if (!classes[k].empty())
            std::printf("  %d car(s): %4zu readings, 5th-95th percentile %.4f .. %.4f\n", k, classes[k].size(),
                        percentile(classes[k], 5), percentile(classes[k], 95));
    }
    std::vector<double> th;
    std::optional<double> prev_hi;
    for (int k = 0; k < 4; k++)
    {
        if (classes[k].empty())
            continue;
        double lo = percentile(classes[k], 5), hi = percentile(classes[k], 95);
        if (prev_hi)
            th.push_back(geo(*prev_hi, lo));
        prev_hi = hi;
    }
    if (th.size() != 3)
        die("The truth file needs readings for 0, 1, 2 and 3+ cars to place all three thresholds.");
    th[0] = std::max(th[0], MIN_T1); // never below the noise a real camera makes even when nothing moves
    return th;
}

// ---------------------------------------------------------------------------------------- reports
static void evaluate(const std::vector<Row> &rows, const Truth &truth, const std::vector<double> &thresholds)
{
    int conf[4][4] = {}; // rows = true level, columns = level the thresholds give
    for (const Row &r : rows)
    {
        if (!settled(truth, r.t))
            continue;
        auto cars = truth.at(static_cast<int>(r.t));
        conf[std::min(cars.first, 3)][to_level(r.ns, thresholds)]++;
        conf[std::min(cars.second, 3)][to_level(r.ew, thresholds)]++;
    }
    int total = 0, ok = 0, near = 0;
    for (int a = 0; a < 4; a++)
        for (int b = 0; b < 4; b++)
        {
            total += conf[a][b];
            if (a == b)
                ok += conf[a][b];
            if (std::abs(a - b) <= 1)
                near += conf[a][b];
        }
    int denominator = std::max(total, 1);
    std::printf("\nAgainst the truth file: exactly right %d/%d = %.0f %%, within one level %d/%d = %.0f %%\n", ok, total,
                100.0 * ok / denominator, near, total, 100.0 * near / denominator);
    std::printf("            level given:   0     1     2     3\n");
    for (int a = 0; a < 4; a++)
    {
        std::printf("  truth = %d%s      ", a, a == 3 ? " (3+)" : "     ");
        for (int b = 0; b < 4; b++)
            std::printf("%6d", conf[a][b]);
        std::printf("\n");
    }
}

static std::string bar(double v)
{
    int n = std::min(20, static_cast<int>(v / 0.15 * 20));
    return std::string(std::max(n, 0), '#');
}

static void print_timeline(const std::vector<Row> &rows, const std::vector<double> &thresholds)
{
    std::printf("\nsecond  NS reading  lvl  |  EW reading  lvl     (bar: 0 .. 0.15 of the zone moving)\n");
    int t_end = static_cast<int>(rows.back().t) + 1;
    for (int s = static_cast<int>(rows.front().t); s < t_end; s++)
    {
        double ns_sum = 0, ew_sum = 0;
        int count = 0;
        for (const Row &r : rows)
        {
            if (s <= r.t && r.t < s + 1)
            {
                ns_sum += r.ns;
                ew_sum += r.ew;
                count++;
            }
        }
        if (count == 0)
            continue;
        double ns = ns_sum / count, ew = ew_sum / count;
        std::printf("%5d   %8.4f   %d   %-20s | %8.4f   %d   %s\n", s, ns, to_level(ns, thresholds), bar(ns).c_str(), ew,
                    to_level(ew, thresholds), bar(ew).c_str());
    }
}

static std::string shortest(double v)
{
    char buffer[64];
    auto result = std::to_chars(buffer, buffer + sizeof buffer, v);
    return std::string(buffer, result.ptr);
}

// ---------------------------------------------------------------------------------------- main
int main(int argc, char **argv)
{
    std::string video, truth_path, csv_path;
    std::optional<std::pair<double, double>> idle, busy;
    std::optional<std::vector<double>> given;
    double learning_rate = LEARNING_RATE; // must be the same as the sender's --learning-rate
    auto number = [&](const char *text) { // a clear message instead of a crash when it is not a number
        try
        {
            std::size_t used = 0;
            double v = std::stod(text, &used);
            if (used != std::string(text).size())
                throw std::invalid_argument("x");
            return v;
        }
        catch (const std::exception &)
        {
            die(std::string("tune_thresholds: not a number: ") + text);
            return 0.0;
        }
    };
    auto need = [&](int i, int count)
    {
        if (i + count >= argc)
            die(std::string("tune_thresholds: ") + argv[i] + " needs " + std::to_string(count) + " value(s)");
    };
    for (int i = 1; i < argc; i++)
    {
        std::string a = argv[i];
        if (a == "-h" || a == "--help")
        {
            std::printf("Usage: tune_thresholds VIDEO [--idle A B --busy A B | --truth FILE.csv | --thresholds T1 T2 T3] [--csv OUT.csv] [--learning-rate R]\n"
                        "  --idle A B        seconds of the clip where the scene is empty\n"
                        "  --busy A B        seconds of the clip that are as busy as you want the top level to be\n"
                        "  --truth FILE.csv  columns second,ns_cars,ew_cars (make_synthetic_video writes one)\n"
                        "  --thresholds ...  judge given thresholds instead of suggesting some\n"
                        "  --csv OUT.csv     also save the readings, second by second\n"
                        "  --learning-rate R must equal the sender's (default %g)\n"
                        "Examples:\n  tune_thresholds clip.avi --idle 3 9 --busy 20 30\n  tune_thresholds synthetic.avi --truth synthetic.truth.csv\n"
                        "(Easier for a live camera: camera/bin/sender --calibrate)\n",
                        LEARNING_RATE);
            return 0;
        }
        else if (a == "--idle")
        {
            need(i, 2);
            idle = {number(argv[i + 1]), number(argv[i + 2])};
            i += 2;
        }
        else if (a == "--busy")
        {
            need(i, 2);
            busy = {number(argv[i + 1]), number(argv[i + 2])};
            i += 2;
        }
        else if (a == "--truth")
        {
            need(i, 1);
            truth_path = argv[++i];
        }
        else if (a == "--thresholds")
        {
            need(i, 3);
            given = std::vector<double>{number(argv[i + 1]), number(argv[i + 2]), number(argv[i + 3])};
            i += 3;
        }
        else if (a == "--learning-rate")
        {
            need(i, 1);
            learning_rate = number(argv[++i]);
        }
        else if (a == "--csv")
        {
            need(i, 1);
            csv_path = argv[++i];
        }
        else if (!a.empty() && a[0] == '-')
            die("tune_thresholds: unknown option " + a);
        else
            video = a;
    }
    if (video.empty())
        die("Usage: tune_thresholds VIDEO [options]   (try --help)");

    auto measured = measure(video, learning_rate);
    double fps = measured.first;
    const std::vector<Row> &rows = measured.second;
    std::printf("%s: %zu frames after the %d-frame warm-up, %.0f fps, usable from %.1f s to %.1f s\n", video.c_str(), rows.size(),
                WARMUP_FRAMES, fps, rows.front().t, rows.back().t);
    std::printf("learning rate %g (the sender must run with the same --learning-rate)\n", learning_rate);
    std::optional<Truth> truth;
    if (!truth_path.empty())
        truth = read_truth(truth_path);

    std::vector<double> th;
    if (given)
    {
        th = *given;
        for (double t : th)
            if (!(t > 0 && t <= 1))
                die("tune_thresholds: --thresholds are fractions of moving pixels: each must be above 0 and at most 1");
        std::sort(th.begin(), th.end());
        std::printf("Using the thresholds you gave.\n");
    }
    else if (truth)
    {
        std::printf("Readings per number of cars:\n");
        th = suggest_from_truth(rows, *truth);
    }
    else if (idle && busy)
    {
        th = suggest_from_ranges(rows, idle->first, idle->second, busy->first, busy->second);
    }
    else
    {
        th = {0.01, 0.04, 0.10};
        std::printf("No --idle/--busy/--truth given: showing the timeline with the sender's default thresholds.\n");
    }

    std::printf("\nThresholds for levels 1, 2, 3:  %.4f %.4f %.4f\n", th[0], th[1], th[2]);
    std::printf("Use:  sender --thresholds %.4f %.4f %.4f --port <port>\n", th[0], th[1], th[2]);
    if (!(th[0] < th[1] && th[1] < th[2]))
        std::printf("WARNING: thresholds are not increasing. The idle and busy readings are too close together; "
                    "improve the lighting/camera angle or choose clearer --idle / --busy spans.\n");

    print_timeline(rows, th);
    if (truth)
        evaluate(rows, *truth, th);
    if (!csv_path.empty())
    {
        std::ofstream f(csv_path);
        if (!f)
            die("Could not write " + csv_path);
        f << "time_s,ns_fraction,ew_fraction\n";
        for (const Row &r : rows)
            f << shortest(r.t) << "," << shortest(r.ns) << "," << shortest(r.ew) << "\n";
        std::printf("\nper-frame readings written to %s\n", csv_path.c_str());
    }
    return 0;
}
